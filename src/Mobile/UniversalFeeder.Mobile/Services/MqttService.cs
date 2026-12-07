using System.Text;
using System.Text.Json;
using MQTTnet;
using MQTTnet.Client;
using MQTTnet.Protocol;
using UniversalFeeder.Shared;

namespace UniversalFeeder.Mobile.Services
{
    public class MqttService : IDisposable
    {
        private IMqttClient? _client;
        private readonly MqttFactory _factory = new();
        private MqttSettings? _settings;
        private volatile bool _userDisconnect;
        private int _reconnectRunning;

        public bool IsConnected => _client?.IsConnected ?? false;
        public event EventHandler<bool>? ConnectionChanged;
        public event EventHandler<(string feederId, string payload)>? LogMessageReceived;
        public event EventHandler<(string feederId, string payload)>? ScheduleListReceived;

        public async Task ConnectAsync()
        {
            _userDisconnect = false;
            _settings ??= await MqttSettings.LoadAsync();

            if (_client == null)
            {
                _client = _factory.CreateMqttClient();
                _client.DisconnectedAsync += OnDisconnectedAsync;
                _client.ApplicationMessageReceivedAsync += OnMessageAsync;
            }

            if (_client.IsConnected)
            {
                return;
            }

            var options = new MqttClientOptionsBuilder()
                .WithTcpServer(_settings.Host, _settings.Port)
                .WithCredentials(_settings.Username, _settings.Password)
                .WithTlsOptions(o =>
                {
                    o.UseTls();
                    o.WithSslProtocols(System.Security.Authentication.SslProtocols.Tls12);
                })
                .WithClientId($"mobile-{Guid.NewGuid():N}"[..23])
                .WithCleanSession()
                .Build();

            try
            {
                await _client.ConnectAsync(options);
                ConnectionChanged?.Invoke(this, true);
            }
            catch (Exception ex)
            {
                System.Diagnostics.Debug.WriteLine($"MQTT Connect Error: {ex}");
                ConnectionChanged?.Invoke(this, false);
                throw;
            }
        }

        public async Task DisconnectAsync()
        {
            _userDisconnect = true;
            if (_client is { IsConnected: true })
            {
                await _client.DisconnectAsync();
            }
            ConnectionChanged?.Invoke(this, false);
        }

        private Task OnDisconnectedAsync(MqttClientDisconnectedEventArgs args)
        {
            ConnectionChanged?.Invoke(this, false);
            System.Diagnostics.Debug.WriteLine($"MQTT Disconnected: reason={args.Reason} exception={args.Exception?.Message}");
            if (_userDisconnect || _client == null)
            {
                return Task.CompletedTask;
            }
            _ = ReconnectLoopAsync();
            return Task.CompletedTask;
        }

        private async Task ReconnectLoopAsync()
        {
            if (System.Threading.Interlocked.Exchange(ref _reconnectRunning, 1) == 1)
            {
                return;
            }
            try
            {
                int attempt = 0;
                while (!_userDisconnect && _client is { IsConnected: false })
                {
                    attempt++;
                    int delayMs = Math.Min(30_000, 2_000 * (int)Math.Pow(2, Math.Min(attempt - 1, 4)));
                    await Task.Delay(delayMs);
                    if (_userDisconnect || _client == null || _client.IsConnected)
                    {
                        return;
                    }
                    try
                    {
                        await _client.ReconnectAsync();
                        ConnectionChanged?.Invoke(this, true);
                        System.Diagnostics.Debug.WriteLine($"MQTT Reconnected after {attempt} attempt(s)");
                        return;
                    }
                    catch (Exception ex)
                    {
                        System.Diagnostics.Debug.WriteLine($"MQTT Reconnect attempt {attempt} failed: {ex.Message}");
                    }
                }
            }
            finally
            {
                System.Threading.Interlocked.Exchange(ref _reconnectRunning, 0);
                // A disconnect that arrived while this loop owned the flag was ignored.
                // If the session is still down, start the one loop that is now allowed to run.
                if (!_userDisconnect && _client is { IsConnected: false })
                {
                    _ = ReconnectLoopAsync();
                }
            }
        }

        private Task OnMessageAsync(MqttApplicationMessageReceivedEventArgs e)
        {
            try
            {
                var topic = e.ApplicationMessage.Topic;
                var segment = e.ApplicationMessage.PayloadSegment;
                var payload = Encoding.UTF8.GetString(segment);
                if (!string.IsNullOrEmpty(topic) && topic.Contains("/logs"))
                {
                    if (TryReadFeederId(topic, "/logs", out var feederId))
                    {
                        LogMessageReceived?.Invoke(this, (feederId, payload));
                    }
                }
                if (!string.IsNullOrEmpty(topic) && topic.Contains("/schedule"))
                {
                    if (TryReadFeederId(topic, "/schedule", out var feederId))
                    {
                        ScheduleListReceived?.Invoke(this, (feederId, payload));
                    }
                }
            }
            catch (Exception ex)
            {
                System.Diagnostics.Debug.WriteLine($"MQTT message handler error: {ex.Message}");
            }
            return Task.CompletedTask;
        }

        private static bool TryReadFeederId(string topic, string suffix, out string feederId)
        {
            feederId = "";
            const string prefix = "feeders/";
            var idx = topic.IndexOf(prefix, StringComparison.Ordinal);
            if (idx < 0)
            {
                return false;
            }
            var start = idx + prefix.Length;
            var end = topic.IndexOf(suffix, start, StringComparison.Ordinal);
            if (end <= start)
            {
                return false;
            }
            feederId = topic.Substring(start, end - start);
            return true;
        }

        public async Task<bool> SendFeedCommandAsync(string feederId, int durationMs = 5000,
            int chimeCount = 3, int chimeDurationMs = 3000, int chimeLeadMs = 0)
        {
            if (_client is not { IsConnected: true }) return false;

            durationMs = Math.Clamp(durationMs, 1, MqttCommands.MaxDurationMs);
            chimeCount = Math.Clamp(chimeCount, 0, MqttCommands.MaxChimeCount);
            chimeDurationMs = Math.Clamp(chimeDurationMs, 1, MqttCommands.MaxChimeDurationMs);
            chimeLeadMs = Math.Clamp(chimeLeadMs, 0, MqttCommands.MaxChimeLeadMs);

            var commandId = Guid.NewGuid().ToString("N");
            await SubscribeToLogsAsync(feederId);
            int chimeBudget = chimeCount * (chimeDurationMs + 1000);
            int timeoutMs = Math.Clamp(durationMs + chimeBudget + chimeLeadMs + 15_000, 5_000, 360_000);
            var wait = WaitForLogAsync(feederId, root =>
            {
                if (!root.TryGetProperty("action", out var action) || action.GetString() != MqttCommands.ActionFeedResult)
                {
                    return null;
                }
                if (!root.TryGetProperty("id", out var idEl) || idEl.GetString() != commandId)
                {
                    return null;
                }
                return root.TryGetProperty("success", out var success) && success.ValueKind == JsonValueKind.True;
            }, timeoutMs);

            var topic = MqttCommands.GetCommandTopic(feederId);
            var payload = JsonSerializer.Serialize(new
            {
                action = MqttCommands.ActionFeed,
                id = commandId,
                ms = durationMs,
                chime_count = chimeCount,
                chime_duration_ms = chimeDurationMs,
                chime_lead_ms = chimeLeadMs
            });

            if (!await PublishAsync(topic, payload))
            {
                return false;
            }
            return await wait;
        }

        public async Task<bool> SendChimeCommandAsync(string feederId, float volume = 1.0f,
            int chimeCount = 3, int chimeDurationMs = 3000)
        {
            if (_client is not { IsConnected: true }) return false;

            var topic = MqttCommands.GetCommandTopic(feederId);
            var payload = JsonSerializer.Serialize(new
            {
                action = MqttCommands.ActionChime,
                vol = volume,
                chime_count = Math.Clamp(chimeCount, 0, MqttCommands.MaxChimeCount),
                chime_duration_ms = Math.Clamp(chimeDurationMs, 1, MqttCommands.MaxChimeDurationMs)
            });
            return await PublishAsync(topic, payload);
        }

        public async Task<bool> SendWifiReconfigureAsync(string feederId)
        {
            if (_client is not { IsConnected: true }) return false;
            var topic = MqttCommands.GetCommandTopic(feederId);
            var payload = JsonSerializer.Serialize(new { action = MqttCommands.ActionWifiReconfigure });
            return await PublishAsync(topic, payload);
        }

        public async Task<bool> SendScheduleAsync(string feederId, object schedule)
        {
            if (_client is not { IsConnected: true }) return false;

            var commandId = Guid.NewGuid().ToString("N");
            await SubscribeToLogsAsync(feederId);
            var wait = WaitForLogAsync(feederId, root =>
            {
                if (!root.TryGetProperty("action", out var action) || action.GetString() != MqttCommands.ActionAckSchedule)
                {
                    return null;
                }
                if (!root.TryGetProperty("id", out var idEl) || idEl.GetString() != commandId)
                {
                    return null;
                }
                return root.TryGetProperty("success", out var success) && success.ValueKind == JsonValueKind.True;
            }, 8000);

            var topic = MqttCommands.GetScheduleTopic(feederId);
            var payload = JsonSerializer.Serialize(new
            {
                action = MqttCommands.ActionSetSchedule,
                id = commandId,
                schedule
            });
            if (!await PublishAsync(topic, payload))
            {
                return false;
            }
            return await wait;
        }

        public async Task<ScheduleFetchResult> RequestScheduleAsync(string feederId, int timeoutMs = 5000)
        {
            if (_client is not { IsConnected: true })
            {
                return new ScheduleFetchResult { Ok = false, Error = "Not connected to MQTT." };
            }

            var scheduleTopic = MqttCommands.GetScheduleTopic(feederId);
            var tcs = new TaskCompletionSource<List<Models.FeedingScheduleEntry>>(TaskCreationOptions.RunContinuationsAsynchronously);

            await _client.SubscribeAsync(scheduleTopic, MqttQualityOfServiceLevel.AtLeastOnce);

            EventHandler<(string feederId, string payload)>? handler = null;
            handler = (_, args) =>
            {
                if (args.feederId != feederId) return;
                try
                {
                    using var doc = JsonDocument.Parse(args.payload);
                    var root = doc.RootElement;
                    if (root.TryGetProperty("action", out var actionEl) &&
                        actionEl.GetString() == MqttCommands.ActionScheduleList &&
                        root.TryGetProperty("schedule", out var schedEl) &&
                        schedEl.ValueKind == JsonValueKind.Array)
                    {
                        var entries = new List<Models.FeedingScheduleEntry>();
                        foreach (var item in schedEl.EnumerateArray())
                        {
                            var timeStr = item.TryGetProperty("time", out var t) ? t.GetString() ?? "00:00" : "00:00";
                            var durationMs = item.TryGetProperty("duration_ms", out var d) ? d.GetInt32() : 5000;
                            var enabled = true;
                            if (item.TryGetProperty("enabled", out var enabledEl))
                            {
                                if (enabledEl.ValueKind == JsonValueKind.False) enabled = false;
                                else if (enabledEl.ValueKind == JsonValueKind.True) enabled = true;
                                else if (enabledEl.ValueKind == JsonValueKind.Number) enabled = enabledEl.GetInt32() != 0;
                            }
                            var chimeLeadMs = item.TryGetProperty("chime_lead_ms", out var cl) ? cl.GetInt32() : 0;
                            var chimeCount = item.TryGetProperty("chime_count", out var cc) ? cc.GetInt32() : 3;
                            var chimeDurationMs = item.TryGetProperty("chime_duration_ms", out var cd) ? cd.GetInt32() : 3000;
                            if (!TimeSpan.TryParseExact(timeStr, @"hh\:mm", null, out var ts))
                                ts = TimeSpan.Zero;
                            entries.Add(new Models.FeedingScheduleEntry
                            {
                                Time = ts,
                                DurationSeconds = durationMs / 1000.0,
                                Enabled = enabled,
                                ChimeLeadSeconds = chimeLeadMs / 1000,
                                ChimeCount = chimeCount,
                                ChimeDurationSeconds = chimeDurationMs / 1000.0
                            });
                        }
                        tcs.TrySetResult(entries);
                    }
                }
                catch (Exception ex)
                {
                    System.Diagnostics.Debug.WriteLine($"Schedule payload ignored: {ex.Message}");
                }
            };

            ScheduleListReceived += handler;

            try
            {
                var cmdTopic = MqttCommands.GetCommandTopic(feederId);
                var payload = JsonSerializer.Serialize(new { action = MqttCommands.ActionGetSchedule });
                if (!await PublishAsync(cmdTopic, payload))
                {
                    return new ScheduleFetchResult { Ok = false, Error = "Could not request the schedule." };
                }

                var timeout = Task.Delay(timeoutMs);
                var completed = await Task.WhenAny(tcs.Task, timeout);
                if (completed != tcs.Task)
                {
                    return new ScheduleFetchResult { Ok = false, Error = "Feeder did not answer with its schedule." };
                }
                return new ScheduleFetchResult { Ok = true, Entries = await tcs.Task };
            }
            finally
            {
                ScheduleListReceived -= handler;
                try
                {
                    if (_client is { IsConnected: true })
                    {
                        await _client.UnsubscribeAsync(scheduleTopic);
                    }
                }
                catch (Exception ex)
                {
                    System.Diagnostics.Debug.WriteLine($"MQTT Unsubscribe error: {ex.Message}");
                }
            }
        }

        public async Task<bool> SubscribeToLogsAsync(string feederId)
        {
            if (_client is not { IsConnected: true }) return false;

            var topic = MqttCommands.GetLogTopic(feederId);
            try
            {
                await _client.SubscribeAsync(topic, MqttQualityOfServiceLevel.AtLeastOnce);
                return true;
            }
            catch (Exception ex)
            {
                System.Diagnostics.Debug.WriteLine($"MQTT Subscribe Error: {ex.Message}");
                return false;
            }
        }

        public async Task<bool> RequestLogsAsync(string feederId, long sinceUnix = 0)
        {
            if (_client is not { IsConnected: true }) return false;

            await SubscribeToLogsAsync(feederId);

            var topic = MqttCommands.GetCommandTopic(feederId);
            var payload = JsonSerializer.Serialize(sinceUnix > 0
                ? new { action = MqttCommands.ActionRequestLogs, since = sinceUnix }
                : (object)new { action = MqttCommands.ActionRequestLogs });
            return await PublishAsync(topic, payload);
        }

        public void Dispose()
        {
            _userDisconnect = true;
            _client?.Dispose();
        }

        private async Task<bool> PublishAsync(string topic, string payload)
        {
            if (_client is not { IsConnected: true }) return false;
            try
            {
                var message = new MqttApplicationMessageBuilder()
                    .WithTopic(topic)
                    .WithPayload(Encoding.UTF8.GetBytes(payload))
                    .WithQualityOfServiceLevel(MqttQualityOfServiceLevel.AtLeastOnce)
                    .Build();
                await _client.PublishAsync(message);
                return true;
            }
            catch (Exception ex)
            {
                System.Diagnostics.Debug.WriteLine($"MQTT Publish Error: {ex.Message}");
                return false;
            }
        }

        private async Task<bool> WaitForLogAsync(string feederId, Func<JsonElement, bool?> match, int timeoutMs)
        {
            var tcs = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
            EventHandler<(string feederId, string payload)>? handler = null;
            handler = (_, args) =>
            {
                if (args.feederId != feederId) return;
                try
                {
                    using var doc = JsonDocument.Parse(args.payload);
                    var matched = match(doc.RootElement);
                    if (matched.HasValue)
                    {
                        tcs.TrySetResult(matched.Value);
                    }
                }
                catch (Exception ex)
                {
                    System.Diagnostics.Debug.WriteLine($"MQTT log ignored: {ex.Message}");
                }
            };
            LogMessageReceived += handler;
            try
            {
                var completed = await Task.WhenAny(tcs.Task, Task.Delay(timeoutMs));
                return completed == tcs.Task && await tcs.Task;
            }
            finally
            {
                LogMessageReceived -= handler;
            }
        }
    }
}
