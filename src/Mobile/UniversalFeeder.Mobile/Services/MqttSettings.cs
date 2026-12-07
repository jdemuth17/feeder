using System.Text.Json;
using System.Text.Json.Serialization;

namespace UniversalFeeder.Mobile.Services;

public sealed class MqttSettings
{
    [JsonPropertyName("host")]
    public string Host { get; set; } = "";

    [JsonPropertyName("port")]
    public int Port { get; set; } = 8883;

    [JsonPropertyName("username")]
    public string Username { get; set; } = "";

    [JsonPropertyName("password")]
    public string Password { get; set; } = "";

    public static async Task<MqttSettings> LoadAsync()
    {
        await using var stream = await FileSystem.OpenAppPackageFileAsync("mqttsettings.json");
        var settings = await JsonSerializer.DeserializeAsync<MqttSettings>(stream) ?? new MqttSettings();
        if (string.IsNullOrWhiteSpace(settings.Host)
            || string.IsNullOrWhiteSpace(settings.Username)
            || string.IsNullOrWhiteSpace(settings.Password))
        {
            throw new InvalidOperationException(
                "mqttsettings.json is missing host, username, or password. Copy mqttsettings.example.json to Resources/Raw/mqttsettings.json.");
        }
        if (settings.Port <= 0)
        {
            settings.Port = 8883;
        }
        return settings;
    }
}

public sealed class ScheduleFetchResult
{
    public bool Ok { get; init; }
    public string? Error { get; init; }
    public List<Models.FeedingScheduleEntry> Entries { get; init; } = new();
}
