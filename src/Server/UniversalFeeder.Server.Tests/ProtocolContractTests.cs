using UniversalFeeder.Shared;

namespace UniversalFeeder.Server.Tests
{
    public class ProtocolContractTests
    {
        private static string RepoFile(string relative)
        {
            var dir = new DirectoryInfo(AppContext.BaseDirectory);
            while (dir != null && !File.Exists(Path.Combine(dir.FullName, "feeder.sln")))
            {
                dir = dir.Parent;
            }
            Assert.NotNull(dir);
            return File.ReadAllText(Path.Combine(dir!.FullName, relative));
        }

        [Fact]
        public void SharedActions_MatchFirmwareLiterals()
        {
            var mqtt = RepoFile("src/Firmware/UniversalFeeder.EspIdf/main/mqtt_service.c");
            var feeding = RepoFile("src/Firmware/UniversalFeeder.EspIdf/main/feeding_sequence.c");
            Assert.Contains(MqttCommands.ActionFeedResult, feeding);
            Assert.Contains(MqttCommands.ActionClearLogs, mqtt);
            Assert.Contains(MqttCommands.ActionWifiReconfigureAck, mqtt);
            Assert.Contains(MqttCommands.ActionAckSchedule, mqtt);

            var limits = RepoFile("src/Firmware/UniversalFeeder.EspIdf/main/include/protocol_limits.h");
            Assert.Contains($"#define FEEDER_MAX_DURATION_MS {MqttCommands.MaxDurationMs}", limits);
            Assert.Contains($"#define FEEDER_MAX_CHIME_COUNT {MqttCommands.MaxChimeCount}", limits);
            Assert.Contains($"#define FEEDER_MAX_CHIME_DURATION_MS {MqttCommands.MaxChimeDurationMs}", limits);
            Assert.Contains($"#define FEEDER_MAX_CHIME_LEAD_MS {MqttCommands.MaxChimeLeadMs}", limits);
        }

        [Fact]
        public void TrackedFirmwareConfig_DoesNotEmbedBrokerPassword()
        {
            var config = RepoFile("src/Firmware/UniversalFeeder.EspIdf/main/include/app_config.h");
            Assert.DoesNotContain("MQTT_PASSWORD", config);
            Assert.Contains("secrets.h", config);
        }
    }
}
