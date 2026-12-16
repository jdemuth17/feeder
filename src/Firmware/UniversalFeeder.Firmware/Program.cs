using System;
using System.Threading;
#if NANOFRAMEWORK
using System.Net.NetworkInformation;
using nanoFramework.Networking;
#endif

namespace UniversalFeeder.Firmware
{
    public class Program
    {
        private static BleProvisioningService _bleService;
        private static MqttService _mqttService;
        private static IFeedingSequenceService _feedingSequence;

        // Set to true to always start in BLE provisioning mode for testing
        private const bool ForceProvisioningMode = true;

        public static void Main()
        {
            try
            {
                Console.WriteLine("Universal Auto-Feeder Firmware Starting...");
                Console.WriteLine($"Force Provisioning Mode: {ForceProvisioningMode}");

                // 1. Check for Wi-Fi Credentials (or force provisioning)
                if (ForceProvisioningMode || !WifiConfigurationService.HasCredentials())
                {
                    StartProvisioningMode();
                }
                else
                {
                    StartNormalMode();
                }
                
                Thread.Sleep(Timeout.Infinite);
            }
            catch (Exception ex)
            {
                Console.WriteLine($"FATAL: {ex.Message}");
                Console.WriteLine($"Stack: {ex.StackTrace}");
                Thread.Sleep(Timeout.Infinite);
            }
        }

        private static void StartProvisioningMode()
        {
            try
            {
                string deviceId = GetUniqueId();
                Console.WriteLine($"Entering Provisioning Mode (BLE) for Device: {deviceId}...");
                _bleService = new BleProvisioningService();
                Console.WriteLine("BleProvisioningService created");
                _bleService.OnCredentialsReceived += (s, e) =>
                {
                    Console.WriteLine("Credentials received. Attempting connection...");
                    WifiConfigurationService.SaveCredentials(_bleService.Ssid, _bleService.Password);
                    
                    string ip = WifiConfigurationService.WaitForIp();
                    if (ip != null)
                    {
                        Console.WriteLine($"Connected! IP: {ip}");
                        _bleService.UpdateIpAddress(ip);
                        
                        // Give mobile app time to read IP
                        Thread.Sleep(5000);
                        
                        Console.WriteLine("Provisioning complete. Rebooting...");
#if NANOFRAMEWORK
                        nanoFramework.Runtime.Native.Power.RebootDevice();
#endif
                    }
                    else
                    {
                        Console.WriteLine("Connection failed. Remaining in provisioning mode.");
                    }
                };
                _bleService.Start("Feeder-Setup", deviceId);
                Console.WriteLine("BLE advertising started successfully");
            }
            catch (Exception ex)
            {
                Console.WriteLine($"BLE ERROR: {ex.Message}");
                Console.WriteLine($"Stack: {ex.StackTrace}");
            }
        }

        private static void StartNormalMode()
        {
            Console.WriteLine("Starting Normal Mode (Wi-Fi)...");
            
            // Connect to Wi-Fi
            WifiConfigurationService.Connect();

            // Setup Services
            var motor = new MotorService();
            var buzzer = new BuzzerService();
            _feedingSequence = new FeedingSequenceService(motor, buzzer);
            
            _mqttService = new MqttService(_feedingSequence, buzzer);
            
            // ESP-IDF is the firmware that ships. Do not put broker passwords in this tree.
            string mqttHost = "your-broker.s1.eu.hivemq.cloud";
            string mqttUser = "";
            string mqttPass = "";
            string clientId = GetUniqueId();

            _mqttService.Start(mqttHost, mqttUser, mqttPass, clientId);
        }

        private static string GetUniqueId()
        {
#if NANOFRAMEWORK
            var ni = NetworkInterface.GetAllNetworkInterfaces()[0];
            var mac = ni.PhysicalAddress;
            return mac[0].ToString("X2") + mac[1].ToString("X2") + mac[2].ToString("X2") + mac[3].ToString("X2") + mac[4].ToString("X2") + mac[5].ToString("X2");
#else
            return "DevFeeder01";
#endif
        }
    }
}
