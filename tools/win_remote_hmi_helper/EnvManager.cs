using System;
using System.Collections.Generic;
using System.IO;
using System.IO.Ports;
using System.Security.Principal;
using System.Text;
using System.Text.RegularExpressions;
using Microsoft.Win32;

namespace BmwCicRemoteHmiHelper
{
    public sealed class SerialPortInfo
    {
        public string PortName;
        public bool IsFtdi;
        public string Description;
        public int LatencyTimer;
        public string DeviceRegPath;

        public SerialPortInfo()
        {
            PortName = "";
            Description = "";
            LatencyTimer = -1;
            DeviceRegPath = "";
        }

        public override string ToString()
        {
            string tag = IsFtdi ? "[FTDI K+DCAN] " : "";
            string lat = LatencyTimer >= 0 ? (" (Latency=" + LatencyTimer + "ms)") : "";
            return tag + PortName + lat + (string.IsNullOrEmpty(Description) ? "" : (" - " + Description));
        }
    }

    public sealed class LatencyResult
    {
        public bool Ok;
        public bool NeedAdmin;
        public string Message;

        public LatencyResult()
        {
            Message = "";
        }
    }

    public sealed class IniSyncResult
    {
        public bool Ok;
        public string Message;
        public List<string> Backups;
        public List<string> Changes;

        public IniSyncResult()
        {
            Message = "";
            Backups = new List<string>();
            Changes = new List<string>();
        }
    }

    public sealed class ProfileInfo
    {
        public string FileName;
        public string FullPath;
        public bool IsRiskyReadOnlyOrFactory;
        public string Warning;

        public ProfileInfo()
        {
            FileName = "";
            FullPath = "";
            Warning = "";
        }

        public override string ToString()
        {
            if (IsRiskyReadOnlyOrFactory)
            {
                return "[注意!] " + FileName;
            }
            return FileName;
        }
    }

    public sealed class NcsEnvReport
    {
        public bool NcsExeExists;
        public string NcsExePath;
        public bool WorkDirExists;
        public bool TrcFileExists;
        public bool ManFileExists;
        public long ManFileBytes;
        public int CicDatenCount;
        public string CicDatenSample;
        public bool ObdIniExists;
        public string ObdIniPort;
        public string ObdIniHardware;
        public string ObdIniRetry;
        public bool EdiabasIniExists;
        public string EdiabasInterface;
        public List<ProfileInfo> Profiles;

        public NcsEnvReport()
        {
            NcsExePath = "";
            CicDatenSample = "";
            ObdIniPort = "";
            ObdIniHardware = "";
            ObdIniRetry = "";
            EdiabasInterface = "";
            Profiles = new List<ProfileInfo>();
        }
    }

    public static class EnvManager
    {
        private static readonly Encoding IniEncoding = Encoding.GetEncoding(1252);

        public static bool IsAdministrator()
        {
            try
            {
                WindowsIdentity identity = WindowsIdentity.GetCurrent();
                WindowsPrincipal principal = new WindowsPrincipal(identity);
                return principal.IsInRole(WindowsBuiltInRole.Administrator);
            }
            catch
            {
                return false;
            }
        }

        public static List<SerialPortInfo> DetectSerialPorts()
        {
            Dictionary<string, SerialPortInfo> map = new Dictionary<string, SerialPortInfo>(StringComparer.OrdinalIgnoreCase);

            // 1. Seed from SerialPort.GetPortNames()
            try
            {
                string[] names = SerialPort.GetPortNames();
                for (int i = 0; i < names.Length; i++)
                {
                    string p = names[i].Trim();
                    if (p.Length == 0) continue;
                    if (!map.ContainsKey(p))
                    {
                        SerialPortInfo info = new SerialPortInfo();
                        info.PortName = p;
                        map[p] = info;
                    }
                }
            }
            catch { }

            // 2. Supplement from SERIALCOMM
            try
            {
                using (RegistryKey key = Registry.LocalMachine.OpenSubKey(@"HARDWARE\DEVICEMAP\SERIALCOMM", false))
                {
                    if (key != null)
                    {
                        string[] valNames = key.GetValueNames();
                        for (int i = 0; i < valNames.Length; i++)
                        {
                            object v = key.GetValue(valNames[i]);
                            string p = v == null ? "" : v.ToString().Trim();
                            if (p.Length == 0) continue;
                            if (!map.ContainsKey(p))
                            {
                                SerialPortInfo info = new SerialPortInfo();
                                info.PortName = p;
                                map[p] = info;
                            }
                        }
                    }
                }
            }
            catch { }

            // 3. Scan FTDIBUS & USB enum for VID_0403 / FTDI adapters and LatencyTimer
            ScanEnumTree(@"SYSTEM\CurrentControlSet\Enum\FTDIBUS", true, map);
            ScanEnumTree(@"SYSTEM\CurrentControlSet\Enum\USB", false, map);

            List<SerialPortInfo> result = new List<SerialPortInfo>(map.Values);
            result.Sort(delegate(SerialPortInfo a, SerialPortInfo b)
            {
                if (a.IsFtdi != b.IsFtdi)
                {
                    return a.IsFtdi ? -1 : 1;
                }
                return string.Compare(a.PortName, b.PortName, StringComparison.OrdinalIgnoreCase);
            });
            return result;
        }

        private static void ScanEnumTree(string rootSubKey, bool isFtdiBus, Dictionary<string, SerialPortInfo> map)
        {
            try
            {
                using (RegistryKey root = Registry.LocalMachine.OpenSubKey(rootSubKey, false))
                {
                    if (root == null) return;
                    string[] devIds = root.GetSubKeyNames();
                    for (int i = 0; i < devIds.Length; i++)
                    {
                        string devId = devIds[i];
                        bool looksFtdi = isFtdiBus || (devId.IndexOf("VID_0403", StringComparison.OrdinalIgnoreCase) >= 0);
                        using (RegistryKey devKey = root.OpenSubKey(devId, false))
                        {
                            if (devKey == null) continue;
                            string[] instances = devKey.GetSubKeyNames();
                            for (int j = 0; j < instances.Length; j++)
                            {
                                string instPath = rootSubKey + "\\" + devId + "\\" + instances[j];
                                using (RegistryKey instKey = devKey.OpenSubKey(instances[j], false))
                                {
                                    if (instKey == null) continue;
                                    object descObj = instKey.GetValue("FriendlyName");
                                    if (descObj == null) descObj = instKey.GetValue("DeviceDesc");
                                    string desc = descObj == null ? "" : descObj.ToString();
                                    string paramPath = instPath + @"\Device Parameters";
                                    using (RegistryKey paramKey = instKey.OpenSubKey("Device Parameters", false))
                                    {
                                        if (paramKey == null) continue;
                                        object portObj = paramKey.GetValue("PortName");
                                        string portName = portObj == null ? "" : portObj.ToString().Trim();
                                        if (string.IsNullOrEmpty(portName) || !portName.StartsWith("COM", StringComparison.OrdinalIgnoreCase))
                                        {
                                            continue;
                                        }

                                        object latObj = paramKey.GetValue("LatencyTimer");
                                        int lat = -1;
                                        if (latObj != null)
                                        {
                                            try { lat = Convert.ToInt32(latObj); } catch { lat = -1; }
                                        }

                                        SerialPortInfo info;
                                        if (!map.TryGetValue(portName, out info))
                                        {
                                            info = new SerialPortInfo();
                                            info.PortName = portName;
                                            map[portName] = info;
                                        }

                                        if (looksFtdi)
                                        {
                                            info.IsFtdi = true;
                                        }
                                        if (!string.IsNullOrEmpty(desc) && string.IsNullOrEmpty(info.Description))
                                        {
                                            info.Description = desc;
                                        }
                                        if (lat >= 0)
                                        {
                                            info.LatencyTimer = lat;
                                        }
                                        if (looksFtdi || string.IsNullOrEmpty(info.DeviceRegPath))
                                        {
                                            info.DeviceRegPath = paramPath;
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
            catch { }
        }

        public static LatencyResult SetFtdiLatencyTo1Ms(string deviceRegPath)
        {
            LatencyResult res = new LatencyResult();
            if (string.IsNullOrEmpty(deviceRegPath))
            {
                res.Ok = false;
                res.Message = "未找到对应的 FTDI 注册表项，无法自动设置 LatencyTimer（请确认已插入 K+DCAN 线并安装 FTDI 驱动）。";
                return res;
            }

            if (!IsAdministrator())
            {
                res.Ok = false;
                res.NeedAdmin = true;
                res.Message = "修改 FTDI LatencyTimer 注册表需要管理员权限，请点击「以管理员重启」。";
                return res;
            }

            try
            {
                using (RegistryKey key = Registry.LocalMachine.OpenSubKey(deviceRegPath, true))
                {
                    if (key == null)
                    {
                        res.Ok = false;
                        res.Message = "无法打开注册表键：" + deviceRegPath;
                        return res;
                    }
                    key.SetValue("LatencyTimer", 1, RegistryValueKind.DWord);
                }
                res.Ok = true;
                res.Message = "已成功将 FTDI LatencyTimer 设为 1ms（若通信异常，可重新插拔 USB 线使其彻底生效）。";
                return res;
            }
            catch (UnauthorizedAccessException)
            {
                res.Ok = false;
                res.NeedAdmin = true;
                res.Message = "权限不足，请以管理员身份运行本程序后再修改 LatencyTimer。";
                return res;
            }
            catch (Exception ex)
            {
                res.Ok = false;
                res.Message = "写入 LatencyTimer 失败：" + ex.Message;
                return res;
            }
        }

        public static IniSyncResult CheckAndSyncIni(string ediabasDir, string comPort)
        {
            IniSyncResult res = new IniSyncResult();
            if (string.IsNullOrEmpty(ediabasDir))
            {
                res.Ok = false;
                res.Message = "EDIABAS 目录不能为空。";
                return res;
            }

            string normalizedPort = NormalizeComPort(comPort);
            if (string.IsNullOrEmpty(normalizedPort))
            {
                res.Ok = false;
                res.Message = "无效的 COM 口名称：" + (comPort ?? "");
                return res;
            }

            string binDir = Path.Combine(ediabasDir, "BIN");
            if (!Directory.Exists(binDir))
            {
                res.Ok = false;
                res.Message = "找不到 EDIABAS BIN 目录：" + binDir;
                return res;
            }

            string stamp = DateTime.Now.ToString("yyyyMMdd_HHmmss");
            try
            {
                // 1. OBD.INI
                string obdPath = Path.Combine(binDir, "OBD.INI");
                string obdContent = File.Exists(obdPath) ? File.ReadAllText(obdPath, IniEncoding) : "[OBD]\r\n";
                bool c1, c2, c3;
                string obdUpdated = UpdateIniValue(obdContent, "OBD", "Port", normalizedPort, out c1);
                obdUpdated = UpdateIniValue(obdUpdated, "OBD", "Hardware", "OBD", out c2);
                obdUpdated = UpdateIniValue(obdUpdated, "OBD", "RETRY", "ON", out c3);

                if (!File.Exists(obdPath) || c1 || c2 || c3)
                {
                    if (File.Exists(obdPath))
                    {
                        string bak = obdPath + ".bak_" + stamp;
                        File.Copy(obdPath, bak, true);
                        res.Backups.Add(bak);
                    }
                    File.WriteAllText(obdPath, obdUpdated, IniEncoding);
                    res.Changes.Add("OBD.INI: Port=" + normalizedPort + ", Hardware=OBD, RETRY=ON");
                }

                // 2. EDIABAS.INI
                string edPath = Path.Combine(binDir, "EDIABAS.INI");
                if (File.Exists(edPath))
                {
                    string edContent = File.ReadAllText(edPath, IniEncoding);
                    bool ce;
                    string edUpdated = UpdateIniValue(edContent, "Configuration", "Interface", "STD:OBD", out ce);
                    if (ce)
                    {
                        string bak = edPath + ".bak_" + stamp;
                        File.Copy(edPath, bak, true);
                        res.Backups.Add(bak);
                        File.WriteAllText(edPath, edUpdated, IniEncoding);
                        res.Changes.Add("EDIABAS.INI: Interface = STD:OBD");
                    }
                }
                else
                {
                    res.Changes.Add("提示：未找到 " + edPath + "（请先安装 BMW Standard Tools）。");
                }

                res.Ok = true;
                if (res.Changes.Count == 0)
                {
                    res.Message = "OBD.INI 与 EDIABAS.INI 已是正确配置（" + normalizedPort + " / STD:OBD），无需修改。";
                }
                else
                {
                    res.Message = "已完成配置文件同步：" + string.Join("；", res.Changes.ToArray());
                }
                return res;
            }
            catch (Exception ex)
            {
                res.Ok = false;
                res.Message = "同步 OBD.INI / EDIABAS.INI 失败：" + ex.Message;
                return res;
            }
        }

        public static string NormalizeComPort(string comPort)
        {
            if (string.IsNullOrEmpty(comPort))
            {
                return "";
            }
            Match m = Regex.Match(comPort.Trim(), @"^COM(\d+)$", RegexOptions.IgnoreCase);
            if (!m.Success)
            {
                return "";
            }
            return "Com" + m.Groups[1].Value;
        }

        public static string ReadIniValue(string content, string sectionName, string keyName)
        {
            if (string.IsNullOrEmpty(content))
            {
                return "";
            }
            string nl;
            string[] lines = TracePatcher.SplitLinesPreserve(content, out nl);
            bool inSection = false;
            string targetSec = "[" + sectionName + "]";

            for (int i = 0; i < lines.Length; i++)
            {
                string trimmed = lines[i].Trim();
                if (trimmed.StartsWith("[") && trimmed.EndsWith("]"))
                {
                    inSection = string.Equals(trimmed, targetSec, StringComparison.OrdinalIgnoreCase);
                    continue;
                }
                if (!inSection || trimmed.Length == 0 || trimmed.StartsWith(";") || trimmed.StartsWith("#"))
                {
                    continue;
                }
                int eq = trimmed.IndexOf('=');
                if (eq > 0)
                {
                    string k = trimmed.Substring(0, eq).Trim();
                    if (string.Equals(k, keyName, StringComparison.OrdinalIgnoreCase))
                    {
                        string v = trimmed.Substring(eq + 1).Trim();
                        int semi = v.IndexOf(';');
                        if (semi >= 0) v = v.Substring(0, semi).Trim();
                        return v;
                    }
                }
            }
            return "";
        }

        public static string UpdateIniValue(string content, string sectionName, string keyName, string newValue, out bool changed)
        {
            changed = false;
            string nl;
            string[] rawLines = TracePatcher.SplitLinesPreserve(content ?? "", out nl);
            List<string> lines = new List<string>(rawLines);
            string targetSec = "[" + sectionName + "]";

            int secIdx = -1;
            int secEndIdx = lines.Count;
            bool inSection = false;

            for (int i = 0; i < lines.Count; i++)
            {
                string trimmed = lines[i].Trim();
                if (trimmed.StartsWith("[") && trimmed.EndsWith("]"))
                {
                    if (inSection)
                    {
                        secEndIdx = i;
                        break;
                    }
                    if (string.Equals(trimmed, targetSec, StringComparison.OrdinalIgnoreCase))
                    {
                        inSection = true;
                        secIdx = i;
                    }
                    continue;
                }

                if (inSection && trimmed.Length > 0 && !trimmed.StartsWith(";") && !trimmed.StartsWith("#"))
                {
                    int eq = lines[i].IndexOf('=');
                    if (eq > 0)
                    {
                        string k = lines[i].Substring(0, eq).Trim();
                        if (string.Equals(k, keyName, StringComparison.OrdinalIgnoreCase))
                        {
                            string oldRaw = lines[i].Substring(eq + 1).Trim();
                            string comment = "";
                            int semi = oldRaw.IndexOf(';');
                            string oldVal = oldRaw;
                            if (semi >= 0)
                            {
                                oldVal = oldRaw.Substring(0, semi).Trim();
                                comment = " " + oldRaw.Substring(semi);
                            }
                            if (string.Equals(oldVal, newValue, StringComparison.OrdinalIgnoreCase))
                            {
                                return content ?? "";
                            }
                            string sep = lines[i].IndexOf(" = ", StringComparison.Ordinal) >= 0 ? " = " : "=";
                            lines[i] = k + sep + newValue + comment;
                            changed = true;
                            return string.Join(nl, lines.ToArray());
                        }
                    }
                }
            }

            if (secIdx < 0)
            {
                if (lines.Count > 0 && lines[lines.Count - 1].Length > 0)
                {
                    lines.Add("");
                }
                lines.Add(targetSec);
                lines.Add(keyName + "=" + newValue);
                changed = true;
                return string.Join(nl, lines.ToArray());
            }

            int insertAt = secEndIdx;
            while (insertAt > secIdx + 1 && string.IsNullOrEmpty(lines[insertAt - 1].Trim()))
            {
                insertAt--;
            }
            lines.Insert(insertAt, keyName + "=" + newValue);
            changed = true;
            return string.Join(nl, lines.ToArray());
        }

        public static NcsEnvReport InspectNcsEnvironment(string ncsDir, string ediabasDir)
        {
            NcsEnvReport report = new NcsEnvReport();
            if (!string.IsNullOrEmpty(ncsDir))
            {
                string exe1 = Path.Combine(ncsDir, @"BIN\NCSEXPER.EXE");
                string exe2 = Path.Combine(ncsDir, "NCSEXPER.EXE");
                if (File.Exists(exe1))
                {
                    report.NcsExeExists = true;
                    report.NcsExePath = exe1;
                }
                else if (File.Exists(exe2))
                {
                    report.NcsExeExists = true;
                    report.NcsExePath = exe2;
                }
                else
                {
                    report.NcsExePath = exe1;
                }

                string workDir = Path.Combine(ncsDir, "WORK");
                report.WorkDirExists = Directory.Exists(workDir);
                if (report.WorkDirExists)
                {
                    string trc = Path.Combine(workDir, "FSW_PSW.TRC");
                    string man = Path.Combine(workDir, "FSW_PSW.MAN");
                    report.TrcFileExists = File.Exists(trc);
                    report.ManFileExists = File.Exists(man);
                    if (report.ManFileExists)
                    {
                        try { report.ManFileBytes = new FileInfo(man).Length; } catch { }
                    }
                }

                // Scan DATEN for CIC.C*
                string datenDir = Path.Combine(ncsDir, "DATEN");
                if (Directory.Exists(datenDir))
                {
                    List<string> samples = new List<string>();
                    try
                    {
                        string[] files = Directory.GetFiles(datenDir, "CIC.C*", SearchOption.AllDirectories);
                        report.CicDatenCount = files.Length;
                        for (int i = 0; i < files.Length && i < 6; i++)
                        {
                            string dirName = Path.GetFileName(Path.GetDirectoryName(files[i]));
                            samples.Add(dirName + "/" + Path.GetFileName(files[i]));
                        }
                    }
                    catch { }
                    report.CicDatenSample = string.Join(", ", samples.ToArray());
                }

                // Scan PFL profiles
                string pflDir = Path.Combine(ncsDir, "PFL");
                if (Directory.Exists(pflDir))
                {
                    try
                    {
                        string[] pfls = Directory.GetFiles(pflDir, "*.PFL");
                        Array.Sort(pfls, StringComparer.OrdinalIgnoreCase);
                        for (int i = 0; i < pfls.Length; i++)
                        {
                            ProfileInfo pi = new ProfileInfo();
                            pi.FileName = Path.GetFileName(pfls[i]);
                            pi.FullPath = pfls[i];
                            if (NcsAutomator.IsRiskyProfileName(pi.FileName))
                            {
                                pi.IsRiskyReadOnlyOrFactory = true;
                                pi.Warning = "疑似只读或恢复出厂 Profile，写入前请务必在 NCS Expert 确认已勾选 FSW_PSW.MAN manipulation！";
                            }
                            report.Profiles.Add(pi);
                        }
                    }
                    catch { }
                }
            }

            if (!string.IsNullOrEmpty(ediabasDir))
            {
                string obdIni = Path.Combine(ediabasDir, @"BIN\OBD.INI");
                if (File.Exists(obdIni))
                {
                    report.ObdIniExists = true;
                    try
                    {
                        string c = File.ReadAllText(obdIni, IniEncoding);
                        report.ObdIniPort = ReadIniValue(c, "OBD", "Port");
                        report.ObdIniHardware = ReadIniValue(c, "OBD", "Hardware");
                        report.ObdIniRetry = ReadIniValue(c, "OBD", "RETRY");
                    }
                    catch { }
                }

                string edIni = Path.Combine(ediabasDir, @"BIN\EDIABAS.INI");
                if (File.Exists(edIni))
                {
                    report.EdiabasIniExists = true;
                    try
                    {
                        string c = File.ReadAllText(edIni, IniEncoding);
                        report.EdiabasInterface = ReadIniValue(c, "Configuration", "Interface");
                    }
                    catch { }
                }
            }

            return report;
        }
    }
}
