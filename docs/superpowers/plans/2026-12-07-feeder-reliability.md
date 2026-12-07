# Feeder Reliability Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Stop the ESP from panicking or ignoring commands, and make the phone report a feed only after the device finishes it.

**Architecture:** The ESP-IDF firmware is the only scheduler and the only component that decides a feed happened. MQTT callbacks enqueue work and return. The phone waits for a `feed_result` with the same `id` it sent. Broker passwords stay in gitignored local files. The Blazor server can still publish a manual feed, and it does not run a second timer.

**Tech Stack:** ESP-IDF C, .NET 10 MAUI, Blazor Server, xUnit, host `gcc` for protocol limit tests.

## Global Constraints

- ESP-IDF firmware under `src/Firmware/UniversalFeeder.EspIdf` is the device that ships. Do not port these fixes onto the nanoFramework tree.
- Motor run time is milliseconds on the wire (`ms` for a feed command, `duration_ms` for a schedule entry). Do not add a second grams-to-time path.
- A feed command is successful only when the device publishes `feed_result` with `success: true` and the same `id`.
- `chime_count` of 0 means no beeps on both feed and chime commands.
- Schedule `enabled` accepts JSON booleans and numbers. `0` is off. Missing means on.
- Do not commit broker passwords, MQTT usernames, or Android signing passwords.
- Do not call `ESP_ERROR_CHECK` from Wi-Fi, IP, or provisioning callbacks.
- Caps: motor `120000` ms, chime count `10`, chime duration `10000` ms, chime lead `60000` ms.
- Scheduled feeds wait for SNTP, or for a restored clock that is already past 2020-01-01 and at least `120000` ms of uptime.

---

### Task 1: Protocol limits and secret extraction

**Files:**
- Create: `src/Firmware/UniversalFeeder.EspIdf/main/include/protocol_limits.h`
- Create: `src/Firmware/UniversalFeeder.EspIdf/main/protocol_limits.c`
- Create: `src/Firmware/UniversalFeeder.EspIdf/test/protocol_limits_test.c`
- Create: `src/Firmware/UniversalFeeder.EspIdf/main/include/secrets.h.example`
- Create: `src/Mobile/UniversalFeeder.Mobile/mqttsettings.example.json`
- Modify: `src/Shared/MqttCommands.cs`
- Modify: `.gitignore`
- Test: `src/Server/UniversalFeeder.Server.Tests/ProtocolContractTests.cs`

**Interfaces:**
- Produces: `feeder_clamp_duration_ms`, `feeder_clamp_feed_chime_count`, `feeder_clamp_chime_command_count`, `feeder_clamp_chime_duration_ms`, `feeder_clamp_chime_lead_ms`, `feeder_schedule_enabled`, `feeder_schedule_clock_trusted`
- Produces: `MqttCommands.ActionFeedResult`, `ActionClearLogs`, `ActionWifiReconfigureAck`, `KeyId`, `MaxDurationMs`, `MaxChimeCount`, `MaxChimeDurationMs`, `MaxChimeLeadMs`

- [x] Write the host test and the C# contract test first.
- [x] Implement the clamps and move broker credentials to gitignored `secrets.h` and `Resources/Raw/mqttsettings.json`.
- [x] Run `gcc` on the host test and `dotnet test` on the server test project.

### Task 2: Firmware must not abort or block the MQTT task

**Files:**
- Modify: `src/Firmware/UniversalFeeder.EspIdf/main/app_main.c`
- Modify: `src/Firmware/UniversalFeeder.EspIdf/main/wifi_manager.c`
- Modify: `src/Firmware/UniversalFeeder.EspIdf/main/motor_control.c`
- Modify: `src/Firmware/UniversalFeeder.EspIdf/main/buzzer_control.c`
- Modify: `src/Firmware/UniversalFeeder.EspIdf/main/log_store.c`
- Modify: `src/Firmware/UniversalFeeder.EspIdf/main/feeding_sequence.c`
- Modify: `src/Firmware/UniversalFeeder.EspIdf/main/include/feeding_sequence.h`
- Delete: `src/Firmware/UniversalFeeder.EspIdf/main/feeding_sequence.h`
- Modify: `src/Firmware/UniversalFeeder.EspIdf/main/mqtt_service.c`
- Modify: `src/Firmware/UniversalFeeder.EspIdf/main/schedule_manager.c`

**Interfaces:**
- Consumes: Task 1 clamps and `MqttCommands` action names mirrored as string literals in `mqtt_service.c` (`feed_result`, `id`)
- Produces: `feeding_sequence_start_full(duration_ms, chime_count, chime_duration_ms, chime_lead_ms, manual, status, command_id)`
- Produces: log JSON `{"action":"feed_result","id":"...","timestamp":N,"success":true|false,"status":"...","manual":true|false}`

- [x] Return `esp_err_t` from Wi-Fi connect, GPIO init, and the IP callback. Restart boot failures from `app_main` after a log line. A failed MQTT start leaves `s_mqtt_started` false so the next IP event retries.
- [x] Copy SSID and password only when they fit in the Wi-Fi config with a terminating NUL (`ssid < 32`, `password < 64`).
- [x] Put command and schedule handling on a worker queue. `request_logs` honors `since`. Delete the post-connect feed cooldown.
- [x] Publish `feed_result` after the motor stops, or immediately when the operation is rejected. Cap duration and chimes inside `feeding_sequence_start_full`. `chime_count == 0` plays nothing.
- [x] Take one mutex around log NVS read-modify-write.
- [x] Trust the schedule clock only through `feeder_schedule_clock_trusted`. Treat numeric `enabled` as a real flag.
- [x] Delete the duplicate `main/feeding_sequence.h`.

### Task 3: Phone tells the truth

**Files:**
- Modify: `src/Mobile/UniversalFeeder.Mobile/Services/MqttService.cs`
- Modify: `src/Mobile/UniversalFeeder.Mobile/ViewModels/DashboardViewModel.cs`
- Modify: `src/Mobile/UniversalFeeder.Mobile/ViewModels/ScheduleViewModel.cs`
- Modify: `src/Mobile/UniversalFeeder.Mobile/ViewModels/ProvisioningViewModel.cs`
- Modify: `src/Mobile/UniversalFeeder.Mobile/Services/LogRepository.cs`
- Modify: `src/Mobile/UniversalFeeder.Mobile/UniversalFeeder.Mobile.csproj`

**Interfaces:**
- Consumes: `feed_result` and `ack_schedule` with `id`
- Produces: `ScheduleFetchResult { bool Ok; string? Error; List<FeedingScheduleEntry> Entries }`
- `SendFeedCommandAsync` returns true only after a matching successful `feed_result`
- `SendScheduleAsync` returns true only after `ack_schedule` with `success: true` for the same `id`

- [x] Load MQTT settings from the app package. Refuse to connect when they are missing. Use normal TLS validation.
- [x] Reconnect only when the user did not call `DisconnectAsync`. Register the disconnect and message handlers once.
- [x] Do not replace a loaded schedule with an empty list on timeout. Do not save a BLE GUID as `UniqueId`.
- [x] Create the SQLite table on first use instead of blocking the constructor.

### Task 4: One scheduler, drop the template pages

**Files:**
- Modify: `src/Server/UniversalFeeder.Server/Program.cs`
- Delete: `src/Server/UniversalFeeder.Server/Jobs/FeedingJob.cs`
- Modify: `src/Server/UniversalFeeder.Server/Services/MqttFeederClient.cs`
- Modify: `src/Server/UniversalFeeder.Server/Components/Pages/ManualFeed.razor`
- Modify: `src/Server/UniversalFeeder.Server/Components/Pages/Schedules.razor`
- Modify: `src/Server/UniversalFeeder.Server/Components/Layout/NavMenu.razor`
- Delete: `src/Server/UniversalFeeder.Server/Components/Pages/Counter.razor`
- Delete: `src/Server/UniversalFeeder.Server/Components/Pages/Weather.razor`
- Delete: `src/Mobile/UniversalFeeder.Mobile/Models/FeedingSchedule.cs`
- Delete: `src/Mobile/UniversalFeeder.Mobile/Services/ScheduleStorageService.cs`
- Modify: `src/Firmware/UniversalFeeder.EspIdf/docs/contracts.md`
- Modify: `src/Firmware/UniversalFeeder.Firmware/Program.cs`

- [x] Remove the Quartz job so the server cannot dispense on a timer.
- [x] Manual feed publishes `action`, `ms`, and the chime fields, and the page says the command was published.
- [x] The schedules page states that the feeder runs the schedule stored on the device.
- [x] Strip broker passwords from the nanoFramework program. That tree is not the shipping firmware.

**Verification:**
- `gcc -I src/Firmware/UniversalFeeder.EspIdf/main/include -o /tmp/protocol_limits_test src/Firmware/UniversalFeeder.EspIdf/test/protocol_limits_test.c src/Firmware/UniversalFeeder.EspIdf/main/protocol_limits.c && /tmp/protocol_limits_test`
- `dotnet test src/Server/UniversalFeeder.Server.Tests/UniversalFeeder.Server.Tests.csproj`
- `git grep` finds no broker password and no `ESP_ERROR_CHECK` in `app_main.c` callbacks or `wifi_manager_connect`
