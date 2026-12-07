namespace UniversalFeeder.Shared
{
    public static class MqttCommands
    {
        // Topic Structure
        public const string TopicRoot = "feeders";
        public const string CommandSuffix = "commands";
        public const string ScheduleSuffix = "schedule";
        public const string LogSuffix = "logs";

        // JSON Keys
        public const string KeyAction = "action";
        public const string KeyDurationMs = "ms";
        public const string KeyChimeLeadMs = "chime_lead_ms";
        public const string KeyChimeCount = "chime_count";
        public const string KeyChimeDurationMs = "chime_duration_ms";
        public const string KeyVolume = "vol";
        public const string KeySchedule = "schedule";
        public const string KeyTime = "time";
        public const string KeyAmount = "amount";
        public const string KeyEnabled = "enabled";
        public const string KeyLog = "log";
        public const string KeyTimestamp = "timestamp";
        public const string KeySuccess = "success";
        public const string KeyStatus = "status";
        public const string KeyManual = "manual";
        public const string KeyId = "id";
        public const string KeySince = "since";

        // Action Values
        public const string ActionFeed = "feed";
        public const string ActionChime = "chime";
        public const string ActionFeedResult = "feed_result";
        public const string ActionSetSchedule = "set_schedule";
        public const string ActionAckSchedule = "ack_schedule";
        public const string ActionGetSchedule = "get_schedule";
        public const string ActionScheduleList = "schedule_list";
        public const string ActionLog = "log";
        public const string ActionRequestLogs = "request_logs";
        public const string ActionClearLogs = "clear_logs";
        public const string ActionWifiReconfigure = "wifi_reconfigure";
        public const string ActionWifiReconfigureAck = "wifi_reconfigure_ack";
        public const string ActionLogsReplayComplete = "logs_replay_complete";

        public const int MaxDurationMs = 120_000;
        public const int MaxChimeCount = 10;
        public const int MaxChimeDurationMs = 10_000;
        public const int MaxChimeLeadMs = 60_000;
        public const int DefaultChimeCount = 3;
        public const int DefaultChimeDurationMs = 3_000;

        public static string GetCommandTopic(string uniqueId) => $"{TopicRoot}/{uniqueId}/{CommandSuffix}";
        public static string GetScheduleTopic(string uniqueId) => $"{TopicRoot}/{uniqueId}/{ScheduleSuffix}";
        public static string GetLogTopic(string uniqueId) => $"{TopicRoot}/{uniqueId}/{LogSuffix}";
    }
}
