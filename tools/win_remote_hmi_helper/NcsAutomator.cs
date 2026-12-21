using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;

namespace BmwCicRemoteHmiHelper
{
    public sealed class NcsAutomationOptions
    {
        public string Chassis;
        public string FaSourceEcu;
        public string NcsExePath;
        public string WorkDir;
        public string ProfileName;
        public int TargetProcessId;
        public IntPtr TargetMainWindow;
        public int StepTimeoutMs;
        public int JobTimeoutMs;
        public int PollIntervalMs;

        public NcsAutomationOptions()
        {
            Chassis = "E89";
            FaSourceEcu = "CAS";
            NcsExePath = @"C:\NCSEXPER\BIN\NCSEXPER.EXE";
            WorkDir = @"C:\NCSEXPER\WORK";
            ProfileName = "";
            TargetProcessId = 0;
            TargetMainWindow = IntPtr.Zero;
            StepTimeoutMs = 15000;
            JobTimeoutMs = 90000;
            PollIntervalMs = 120;
        }
    }

    public sealed class NcsAutomationResult
    {
        public bool Ok;
        public bool Aborted;
        public bool SafetyLockTripped;
        public string Message;

        public NcsAutomationResult()
        {
            Message = "";
        }
    }

    public sealed class NcsAutomator
    {
        private const int WM_COMMAND = 0x0111;
        private const int BM_CLICK = 0x00F5;
        private const int LB_GETCOUNT = 0x018B;
        private const int LB_GETTEXT = 0x0189;
        private const int LB_GETTEXTLEN = 0x018A;
        private const int LB_SETCURSEL = 0x0186;
        private const int LBN_SELCHANGE = 1;
        private const int GWL_ID = -12;
        private const int GWL_STYLE = -16;
        private const int WS_VISIBLE = 0x10000000;

        private delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern bool EnumWindows(EnumWindowsProc lpEnumFunc, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern bool EnumChildWindows(IntPtr hWndParent, EnumWindowsProc lpEnumFunc, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

        [DllImport("user32.dll", CharSet = CharSet.Auto)]
        private static extern int GetWindowText(IntPtr hWnd, StringBuilder lpString, int nMaxCount);

        [DllImport("user32.dll", CharSet = CharSet.Auto)]
        private static extern int GetWindowTextLength(IntPtr hWnd);

        [DllImport("user32.dll", CharSet = CharSet.Auto)]
        private static extern int GetClassName(IntPtr hWnd, StringBuilder lpClassName, int nMaxCount);

        [DllImport("user32.dll")]
        private static extern bool IsWindowVisible(IntPtr hWnd);

        [DllImport("user32.dll")]
        private static extern bool IsWindow(IntPtr hWnd);

        [DllImport("user32.dll")]
        private static extern IntPtr GetParent(IntPtr hWnd);

        [DllImport("user32.dll")]
        private static extern int GetWindowLong(IntPtr hWnd, int nIndex);

        [DllImport("user32.dll", CharSet = CharSet.Auto)]
        private static extern IntPtr SendMessage(IntPtr hWnd, int msg, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll", CharSet = CharSet.Auto)]
        private static extern IntPtr SendMessage(IntPtr hWnd, int msg, IntPtr wParam, StringBuilder lParam);

        [DllImport("user32.dll")]
        private static extern bool PostMessage(IntPtr hWnd, int msg, IntPtr wParam, IntPtr lParam);

        [DllImport("user32.dll")]
        private static extern bool SetForegroundWindow(IntPtr hWnd);

        private volatile bool _abortRequested;

        public Action<string> OnLog;

        private static readonly string[] ForbiddenOtherEcus = new string[]
        {
            "CAS", "FRM", "NFRM", "KOMBI", "DME", "DDE", "EGS", "DSC",
            "JBBF", "JBE", "IHKA", "LM", "LMA", "MASK", "CCC", "PDC",
            "EKPM", "MRS", "ABG", "ACSM", "EPS", "SZL", "FZD", "CID"
        };

        private static readonly string[] ErrorPopupKeywords = new string[]
        {
            "error", "fehler", "coapi", "ediabas", "ifh-",
            "bestimmt nicht", "not found", "abgebrochen", "ungueltig", "ungültig"
        };

        private static readonly string[] RiskyProfileTokens = new string[]
        {
            "default", "factory", "werkseinstellung", "werk", "dummy"
        };

        public static bool IsRiskyProfileName(string profileName)
        {
            if (string.IsNullOrEmpty(profileName))
            {
                return false;
            }
            string lower = profileName.ToLowerInvariant();
            for (int i = 0; i < RiskyProfileTokens.Length; i++)
            {
                if (lower.Contains(RiskyProfileTokens[i]))
                {
                    return true;
                }
            }
            if (lower.Contains("expert") && !lower.Contains("manip") && !lower.Contains("man"))
            {
                return true;
            }
            return false;
        }

        public void RequestAbort()
        {
            _abortRequested = true;
            Log("收到急停指令，正在中止自动化流程...");
        }

        public void ResetAbort()
        {
            _abortRequested = false;
        }

        private void Log(string msg)
        {
            Action<string> cb = OnLog;
            if (cb != null)
            {
                try { cb(msg); } catch { }
            }
        }

        public Task<NcsAutomationResult> RunAutoReadCicAsync(NcsAutomationOptions opt)
        {
            return Task.Factory.StartNew(delegate()
            {
                return RunAutoReadCic(opt);
            });
        }

        public Task<NcsAutomationResult> RunAutoWriteCicAsync(NcsAutomationOptions opt)
        {
            return Task.Factory.StartNew(delegate()
            {
                return RunAutoWriteCic(opt);
            });
        }

        public NcsAutomationResult RunAutoReadCic(NcsAutomationOptions opt)
        {
            return ExecuteWorkflow(opt, false);
        }

        public NcsAutomationResult RunAutoWriteCic(NcsAutomationOptions opt)
        {
            return ExecuteWorkflow(opt, true);
        }

        private NcsAutomationResult ExecuteWorkflow(NcsAutomationOptions opt, bool isWrite)
        {
            ResetAbort();
            NcsAutomationResult res = new NcsAutomationResult();
            string targetJob = isWrite ? "SG_CODIEREN" : "CODIERDATEN_LESEN";

            if (opt == null)
            {
                res.Ok = false;
                res.Message = "参数为空。";
                return res;
            }

            if (isWrite)
            {
                if (IsRiskyProfileName(opt.ProfileName))
                {
                    res.Ok = false;
                    res.SafetyLockTripped = true;
                    res.Message = "安全硬锁已拦截：当前 Profile (" + opt.ProfileName + ") 疑似出厂/只读模式，严禁执行 SG_CODIEREN！";
                    Log(res.Message);
                    return res;
                }

                string trcPath = Path.Combine(opt.WorkDir, "FSW_PSW.TRC");
                string manPath = Path.Combine(opt.WorkDir, "FSW_PSW.MAN");
                string manErr;
                if (!TracePatcher.VerifyManMatchesSingleRemoteHmiChange(trcPath, manPath, "aktiv", out manErr))
                {
                    res.Ok = false;
                    res.SafetyLockTripped = true;
                    res.Message = "安全硬锁已拦截：FSW_PSW.MAN 校验失败 — " + manErr;
                    Log(res.Message);
                    return res;
                }
            }

            uint targetPid = 0;
            IntPtr mainHwnd = IntPtr.Zero;
            if (!ResolveMainWindow(opt, out targetPid, out mainHwnd, ref res))
            {
                return res;
            }

            Log("已附着 NCS Expert 窗口 (PID=" + targetPid + ", HWND=0x" + mainHwnd.ToInt64().ToString("X") + ")，目标=" + targetJob);

            try
            {
                SetForegroundWindow(mainHwnd);

                // Step 1: Check error popups
                string popupErr;
                if (CheckAbortOrErrorPopup(targetPid, mainHwnd, out popupErr, ref res))
                {
                    return res;
                }

                // Step 2: Navigate to CIC selection if not already locked to CIC.
                bool alreadyAtCic = IsMainWindowShowingCic(mainHwnd);
                if (!alreadyAtCic)
                {
                    // Trigger F1 (VIN/ZCS/FA) if visible and chassis isn't loaded yet
                    IntPtr f1Btn = FindButton(mainHwnd, new string[] { "VIN/ZCS/FA", "FG/ZCS/FA", "F1" });
                    if (f1Btn != IntPtr.Zero)
                    {
                        Log("步骤 1/5：点击 F1 (VIN/ZCS/FA)...");
                        ClickButton(f1Btn);
                        if (!WaitAndHandleChassisAndFaDialogs(targetPid, mainHwnd, opt, ref res))
                        {
                            return res;
                        }
                    }

                    // Click F6 (Back) if visible to reach Process ECU stage
                    IntPtr f6Btn = FindButton(mainHwnd, new string[] { "Back", "Zurück", "Zurueck", "F6" });
                    if (f6Btn != IntPtr.Zero && FindButton(mainHwnd, new string[] { "Process ECU", "SG bearbeiten", "F4" }) == IntPtr.Zero)
                    {
                        Log("步骤 2/5：点击 F6 (Back/Zurück) 返回模块选择界面...");
                        ClickButton(f6Btn);
                        Thread.Sleep(Math.Max(80, opt.PollIntervalMs));
                    }

                    if (CheckAbortOrErrorPopup(targetPid, mainHwnd, out popupErr, ref res))
                    {
                        return res;
                    }

                    // Click F4 (Process ECU / SG bearbeiten)
                    IntPtr f4Btn = WaitForButton(targetPid, mainHwnd, new string[] { "Process ECU", "SG bearbeiten", "F4" }, opt.StepTimeoutMs, opt.PollIntervalMs, ref res);
                    if (f4Btn == IntPtr.Zero)
                    {
                        return res;
                    }
                    Log("步骤 3/5：点击 F4 (Process ECU/SG bearbeiten)，精确选择 CIC...");
                    ClickButton(f4Btn);

                    if (!SelectExactItemInDialogList(targetPid, mainHwnd, new string[] { "Choose ECU", "Steuergerät", "Steuergeraet", "ECU" }, "CIC", opt.StepTimeoutMs, opt.PollIntervalMs, ref res))
                    {
                        return res;
                    }
                }
                else
                {
                    Log("检测到主窗口已选中 CIC 模块，跳过重复选车步骤，继续执行精确校验...");
                }

                if (CheckAbortOrErrorPopup(targetPid, mainHwnd, out popupErr, ref res))
                {
                    return res;
                }

                // Step 3: Change Job if current main window doesn't already show exact targetJob
                if (!IsMainWindowShowingJob(mainHwnd, targetJob))
                {
                    IntPtr f2Btn = WaitForButton(targetPid, mainHwnd, new string[] { "Change job", "Job ändern", "Job aendern", "F2" }, opt.StepTimeoutMs, opt.PollIntervalMs, ref res);
                    if (f2Btn == IntPtr.Zero)
                    {
                        return res;
                    }
                    Log("步骤 4/5：点击 F2 (Change job/Job ändern)，精确选择 " + targetJob + "...");
                    ClickButton(f2Btn);

                    if (!SelectExactItemInDialogList(targetPid, mainHwnd, new string[] { "Choose job", "Job auswählen", "Job auswaehlen", "Job" }, targetJob, opt.StepTimeoutMs, opt.PollIntervalMs, ref res))
                    {
                        return res;
                    }
                }

                if (CheckAbortOrErrorPopup(targetPid, mainHwnd, out popupErr, ref res))
                {
                    return res;
                }

                // Step 4: Final quadruple hard lock check immediately before pressing Execute Job (F3)
                string lockErr;
                if (!VerifyWindowLockedToCicForJob(mainHwnd, targetJob, opt.ProfileName, isWrite, opt.WorkDir, out lockErr))
                {
                    res.Ok = false;
                    res.SafetyLockTripped = true;
                    res.Message = "终极安全硬锁已拦截（未点击 Execute Job）：" + lockErr;
                    Log(res.Message);
                    return res;
                }

                IntPtr f3Btn = WaitForButton(targetPid, mainHwnd, new string[] { "Execute job", "Job ausführen", "Job ausfuehren", "F3" }, opt.StepTimeoutMs, opt.PollIntervalMs, ref res);
                if (f3Btn == IntPtr.Zero)
                {
                    return res;
                }

                Log("步骤 5/5：四重硬锁全部通过！执行 " + targetJob + " (CIC)...");
                ClickButton(f3Btn);

                // Step 5: Wait for completion or error popup
                return WaitForJobCompletion(targetPid, mainHwnd, targetJob, isWrite, opt.JobTimeoutMs, opt.PollIntervalMs);
            }
            catch (Exception ex)
            {
                res.Ok = false;
                res.Message = "自动化过程异常中止：" + ex.Message;
                Log(res.Message);
                return res;
            }
        }

        public bool VerifyWindowLockedToCicForJob(IntPtr mainHwnd, string expectedJob, string profileName, bool isWrite, string workDir, out string error)
        {
            error = "";
            if (mainHwnd == IntPtr.Zero || !IsWindow(mainHwnd))
            {
                error = "主窗口句柄无效。";
                return false;
            }

            // Collect all text inside the main window.
            string snapshot = CollectWindowText(mainHwnd);
            string upper = snapshot.ToUpperInvariant();

            // 1. Refuse Process Car / whole-vehicle coding mode
            if (isWrite && (upper.Contains("PROCESS CAR") || upper.Contains("FG-NR") && upper.Contains("CODE CAR") || upper.Contains("GESAMTCODIERUNG")))
            {
                // Only block if it actively signals whole-car coding in a selected state
                if (Regex.IsMatch(upper, @"(ACTIVE|MODE|MODUS)\s*[:=]\s*(PROCESS CAR|CODE CAR|GESAMTCODIERUNG)"))
                {
                    error = "检测到整车编码模式（Process Car），已严禁写入！";
                    return false;
                }
            }

            // 2. Must explicitly indicate CIC as the selected ECU/SG
            bool hasExplicitCicLabel = Regex.IsMatch(upper, @"(^|[\r\n\s])(SG|ECU|MODULE|STEUERGERÄT|STEUERGERAET)\s*[:=\-]\s*CIC(\.[A-Z0-9]+|\b)");
            bool hasCicToken = Regex.IsMatch(upper, @"\bCIC\b");
            if (!hasExplicitCicLabel && !hasCicToken)
            {
                error = "主窗口未明确显示当前模块为 CIC（窗口快照：" + CompactSnippet(snapshot) + "）。";
                return false;
            }

            // 3. Ensure another ECU is NOT the explicitly selected SG/ECU
            MatchCollection ecuLabels = Regex.Matches(upper, @"(^|[\r\n\s])(SG|ECU|MODULE|STEUERGERÄT|STEUERGERAET)\s*[:=\-]\s*([A-Z0-9_]+)");
            for (int i = 0; i < ecuLabels.Count; i++)
            {
                string val = ecuLabels[i].Groups[3].Value;
                if (!string.Equals(val, "CIC", StringComparison.OrdinalIgnoreCase) && !val.StartsWith("CIC.", StringComparison.OrdinalIgnoreCase))
                {
                    error = "检测到当前选中模块不是 CIC，而是 " + val + "！已急停拦截！";
                    return false;
                }
                for (int j = 0; j < ForbiddenOtherEcus.Length; j++)
                {
                    if (string.Equals(val, ForbiddenOtherEcus[j], StringComparison.OrdinalIgnoreCase))
                    {
                        error = "检测到危险目标模块 " + val + "！已急停拦截！";
                        return false;
                    }
                }
            }

            // 4. Job must match exact target job
            string jobUpper = (expectedJob ?? "").ToUpperInvariant();
            if (string.IsNullOrEmpty(jobUpper) || !Regex.IsMatch(upper, @"\b" + Regex.Escape(jobUpper) + @"\b"))
            {
                error = "主窗口当前 Job 与期望 (" + jobUpper + ") 不一致（窗口快照：" + CompactSnippet(snapshot) + "）。";
                return false;
            }

            // Ensure no conflicting dangerous job appears in Job: label
            MatchCollection jobLabels = Regex.Matches(upper, @"(^|[\r\n\s])JOB\s*[:=\-]\s*([A-Z0-9_]+)");
            for (int i = 0; i < jobLabels.Count; i++)
            {
                string jv = jobLabels[i].Groups[2].Value;
                if (!string.Equals(jv, jobUpper, StringComparison.OrdinalIgnoreCase))
                {
                    error = "检测到当前 Job 标签为 " + jv + "，与期望 " + jobUpper + " 不符！";
                    return false;
                }
            }

            // 5. Extra locks for write job SG_CODIEREN
            if (isWrite)
            {
                if (IsRiskyProfileName(profileName))
                {
                    error = "Profile 名称 (" + profileName + ") 疑似只读或出厂默认配置。";
                    return false;
                }
                if (upper.Contains("FACTORY") || upper.Contains("WERKSEINSTELLUNG"))
                {
                    error = "主窗口检测到 Factory/Werkseinstellung 出厂恢复模式，严禁写入！";
                    return false;
                }
                string trcPath = Path.Combine(workDir, "FSW_PSW.TRC");
                string manPath = Path.Combine(workDir, "FSW_PSW.MAN");
                string manErr;
                if (!TracePatcher.VerifyManMatchesSingleRemoteHmiChange(trcPath, manPath, "aktiv", out manErr))
                {
                    error = "FSW_PSW.MAN 终极复核未通过：" + manErr;
                    return false;
                }
            }

            return true;
        }

        private bool ResolveMainWindow(NcsAutomationOptions opt, out uint pid, out IntPtr hwnd, ref NcsAutomationResult res)
        {
            pid = 0;
            hwnd = IntPtr.Zero;

            if (opt.TargetMainWindow != IntPtr.Zero && IsWindow(opt.TargetMainWindow))
            {
                hwnd = opt.TargetMainWindow;
                GetWindowThreadProcessId(hwnd, out pid);
                return true;
            }

            if (opt.TargetProcessId > 0)
            {
                try
                {
                    Process p = Process.GetProcessById(opt.TargetProcessId);
                    pid = (uint)p.Id;
                    hwnd = FindBestMainWindow(pid);
                    if (hwnd != IntPtr.Zero) return true;
                }
                catch { }
                res.Ok = false;
                res.Message = "找不到目标进程窗口 (PID=" + opt.TargetProcessId + ")。";
                return false;
            }

            Process[] existing = Process.GetProcessesByName("NCSEXPER");
            if (existing.Length > 0)
            {
                pid = (uint)existing[0].Id;
                hwnd = FindBestMainWindow(pid);
                if (hwnd != IntPtr.Zero)
                {
                    return true;
                }
            }

            if (string.IsNullOrEmpty(opt.NcsExePath) || !File.Exists(opt.NcsExePath))
            {
                res.Ok = false;
                res.Message = "未检测到运行中的 NCS Expert，且找不到程序：" + (opt.NcsExePath ?? "");
                return false;
            }

            try
            {
                Log("正在启动 NCS Expert：" + opt.NcsExePath);
                ProcessStartInfo psi = new ProcessStartInfo(opt.NcsExePath);
                psi.WorkingDirectory = Path.GetDirectoryName(opt.NcsExePath);
                Process proc = Process.Start(psi);
                if (proc == null)
                {
                    res.Ok = false;
                    res.Message = "启动 NCSEXPER.EXE 失败。";
                    return false;
                }
                pid = (uint)proc.Id;
                int waited = 0;
                while (waited < opt.StepTimeoutMs)
                {
                    if (_abortRequested)
                    {
                        res.Ok = false;
                        res.Aborted = true;
                        res.Message = "用户已急停取消。";
                        return false;
                    }
                    hwnd = FindBestMainWindow(pid);
                    if (hwnd != IntPtr.Zero)
                    {
                        return true;
                    }
                    Thread.Sleep(Math.Max(100, opt.PollIntervalMs));
                    waited += Math.Max(100, opt.PollIntervalMs);
                }
                res.Ok = false;
                res.Message = "等待 NCS Expert 主窗口超时。";
                return false;
            }
            catch (Exception ex)
            {
                res.Ok = false;
                res.Message = "启动 NCS Expert 异常：" + ex.Message;
                return false;
            }
        }

        private bool WaitAndHandleChassisAndFaDialogs(uint pid, IntPtr mainHwnd, NcsAutomationOptions opt, ref NcsAutomationResult res)
        {
            // Click F3 (ZCS/FA f. ECU) if it appears in main window
            Thread.Sleep(Math.Max(80, opt.PollIntervalMs));
            string popupErr;
            if (CheckAbortOrErrorPopup(pid, mainHwnd, out popupErr, ref res))
            {
                return false;
            }

            IntPtr f3ReadFa = FindButton(mainHwnd, new string[] { "ZCS/FA f. ECU", "ZCS/FA f. SG", "F3" });
            if (f3ReadFa != IntPtr.Zero)
            {
                ClickButton(f3ReadFa);
            }

            // Choose chassis dialog (e.g. E89 / E60 / E70)
            if (!SelectExactItemInDialogList(pid, mainHwnd, new string[] { "Choose CHASSIS", "Baureihe", "CHASSIS" }, opt.Chassis, opt.StepTimeoutMs, opt.PollIntervalMs, ref res))
            {
                return false;
            }

            // Choose FA source ECU dialog (e.g. CAS / FRM / NFRM / LMA)
            if (!SelectExactItemInDialogList(pid, mainHwnd, new string[] { "Choose ECU", "Steuergerät", "Steuergeraet", "ECU" }, opt.FaSourceEcu, opt.StepTimeoutMs, opt.PollIntervalMs, ref res))
            {
                return false;
            }

            return true;
        }

        private bool SelectExactItemInDialogList(uint pid, IntPtr mainHwnd, string[] titleHints, string exactItem, int timeoutMs, int pollMs, ref NcsAutomationResult res)
        {
            int waited = 0;
            int step = Math.Max(60, pollMs);
            while (waited < timeoutMs)
            {
                string popupErr;
                if (CheckAbortOrErrorPopup(pid, mainHwnd, out popupErr, ref res))
                {
                    return false;
                }

                List<IntPtr> wins = GetProcessVisibleWindows(pid);
                for (int i = 0; i < wins.Count; i++)
                {
                    IntPtr w = wins[i];
                    if (w == mainHwnd) continue;
                    string title = GetText(w);
                    if (!MatchesAny(title, titleHints))
                    {
                        continue;
                    }

                    IntPtr lb = FindChildByClass(w, "ListBox");
                    if (lb == IntPtr.Zero) continue;

                    int idx = FindExactListBoxItem(lb, exactItem);
                    if (idx < 0)
                    {
                        res.Ok = false;
                        res.SafetyLockTripped = true;
                        res.Message = "安全硬锁已拦截：弹窗「" + title + "」列表中未找到精确匹配项「" + exactItem + "」！";
                        Log(res.Message);
                        return false;
                    }

                    SendMessage(lb, LB_SETCURSEL, new IntPtr(idx), IntPtr.Zero);
                    int ctrlId = GetWindowLong(lb, GWL_ID);
                    IntPtr parent = GetParent(lb);
                    if (parent == IntPtr.Zero) parent = w;
                    IntPtr wParam = new IntPtr((LBN_SELCHANGE << 16) | (ctrlId & 0xFFFF));
                    SendMessage(parent, WM_COMMAND, wParam, lb);
                    Thread.Sleep(50);

                    IntPtr okBtn = FindButton(w, new string[] { "OK", "Ok", "确定" });
                    if (okBtn == IntPtr.Zero)
                    {
                        res.Ok = false;
                        res.Message = "弹窗「" + title + "」中未找到 OK 按钮。";
                        return false;
                    }
                    ClickButton(okBtn);
                    Log("已在弹窗「" + title + "」精确选择「" + exactItem + "」并确认。");
                    Thread.Sleep(Math.Max(80, step));
                    return true;
                }

                Thread.Sleep(step);
                waited += step;
            }

            res.Ok = false;
            res.Message = "等待弹窗（" + string.Join("/", titleHints) + "）超时。";
            Log(res.Message);
            return false;
        }

        private NcsAutomationResult WaitForJobCompletion(uint pid, IntPtr mainHwnd, string targetJob, bool isWrite, int timeoutMs, int pollMs)
        {
            NcsAutomationResult res = new NcsAutomationResult();
            int waited = 0;
            int step = Math.Max(80, pollMs);
            while (waited < timeoutMs)
            {
                string popupErr;
                if (CheckAbortOrErrorPopup(pid, mainHwnd, out popupErr, ref res))
                {
                    return res;
                }

                string text = CollectWindowText(mainHwnd);
                string upper = text.ToUpperInvariant();
                if (upper.Contains("CODING ENDED") || upper.Contains("CODIERUNG BEENDET") ||
                    upper.Contains("JOB ENDED") || upper.Contains("JOB BEENDET"))
                {
                    res.Ok = true;
                    res.Message = isWrite
                        ? "NCS Expert 已报告 SG_CODIEREN 完成！请立即点击「清零 FSW_PSW.MAN」，并重启 CIC 查看效果。"
                        : "NCS Expert 已报告 CODIERDATEN_LESEN 读取完成！请查看下方 FSW_PSW.TRC 分析与 Diff 预览。";
                    Log(res.Message);
                    return res;
                }

                Thread.Sleep(step);
                waited += step;
            }

            res.Ok = false;
            res.Message = "等待 " + targetJob + " 结束信号超时（请在 NCS Expert 窗口核实状态，切勿盲目断电）。";
            Log(res.Message);
            return res;
        }

        private bool CheckAbortOrErrorPopup(uint pid, IntPtr mainHwnd, out string errorText, ref NcsAutomationResult res)
        {
            errorText = "";
            if (_abortRequested)
            {
                res.Ok = false;
                res.Aborted = true;
                res.Message = "已按用户请求急停中止。";
                return true;
            }

            List<IntPtr> wins = GetProcessVisibleWindows(pid);
            for (int i = 0; i < wins.Count; i++)
            {
                IntPtr w = wins[i];
                if (w == mainHwnd) continue;
                string title = GetText(w);
                string body = CollectWindowText(w);
                string combined = (title + " " + body).ToLowerInvariant();
                for (int k = 0; k < ErrorPopupKeywords.Length; k++)
                {
                    if (combined.Contains(ErrorPopupKeywords[k]))
                    {
                        errorText = "检测到 NCS Expert 错误弹窗 [" + title + "]: " + CompactSnippet(body);
                        res.Ok = false;
                        res.SafetyLockTripped = true;
                        res.Message = "异常弹窗急停：" + errorText;
                        Log(res.Message);
                        return true;
                    }
                }
            }
            return false;
        }

        private IntPtr WaitForButton(uint pid, IntPtr mainHwnd, string[] labels, int timeoutMs, int pollMs, ref NcsAutomationResult res)
        {
            int waited = 0;
            int step = Math.Max(60, pollMs);
            while (waited < timeoutMs)
            {
                string popupErr;
                if (CheckAbortOrErrorPopup(pid, mainHwnd, out popupErr, ref res))
                {
                    return IntPtr.Zero;
                }
                IntPtr btn = FindButton(mainHwnd, labels);
                if (btn != IntPtr.Zero)
                {
                    return btn;
                }
                Thread.Sleep(step);
                waited += step;
            }
            res.Ok = false;
            res.Message = "等待按钮（" + string.Join("/", labels) + "）超时。";
            Log(res.Message);
            return IntPtr.Zero;
        }

        private bool IsMainWindowShowingCic(IntPtr mainHwnd)
        {
            string upper = CollectWindowText(mainHwnd).ToUpperInvariant();
            return Regex.IsMatch(upper, @"(^|[\r\n\s])(SG|ECU|MODULE|STEUERGERÄT|STEUERGERAET)\s*[:=\-]\s*CIC(\.[A-Z0-9]+|\b)");
        }

        private bool IsMainWindowShowingJob(IntPtr mainHwnd, string jobName)
        {
            string upper = CollectWindowText(mainHwnd).ToUpperInvariant();
            return Regex.IsMatch(upper, @"(^|[\r\n\s])JOB\s*[:=\-]\s*" + Regex.Escape(jobName.ToUpperInvariant()) + @"\b");
        }

        private static void ClickButton(IntPtr hBtn)
        {
            PostMessage(hBtn, BM_CLICK, IntPtr.Zero, IntPtr.Zero);
        }

        private static int FindExactListBoxItem(IntPtr lb, string exactText)
        {
            int count = SendMessage(lb, LB_GETCOUNT, IntPtr.Zero, IntPtr.Zero).ToInt32();
            for (int i = 0; i < count; i++)
            {
                int len = SendMessage(lb, LB_GETTEXTLEN, new IntPtr(i), IntPtr.Zero).ToInt32();
                if (len < 0) continue;
                StringBuilder sb = new StringBuilder(len + 4);
                SendMessage(lb, LB_GETTEXT, new IntPtr(i), sb);
                string item = sb.ToString().Trim();
                if (string.Equals(item, exactText, StringComparison.OrdinalIgnoreCase))
                {
                    return i;
                }
            }
            return -1;
        }

        private static bool IsEffectivelyVisible(IntPtr hWnd)
        {
            if (IsWindowVisible(hWnd)) return true;
            // In non-interactive desktops (e.g. automated tests over SSH), IsWindowVisible()
            // can return false even for shown windows/controls whose WS_VISIBLE style bit is set.
            int style = GetWindowLong(hWnd, GWL_STYLE);
            return (style & WS_VISIBLE) != 0;
        }

        private static IntPtr FindButton(IntPtr parent, string[] textHints)
        {
            IntPtr found = IntPtr.Zero;
            EnumChildWindows(parent, delegate(IntPtr child, IntPtr lParam)
            {
                if (!IsEffectivelyVisible(child)) return true;
                string cls = GetWindowClass(child);
                if (cls.IndexOf("BUTTON", StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    string txt = GetText(child).Replace("&", "").Trim();
                    for (int i = 0; i < textHints.Length; i++)
                    {
                        if (string.Equals(txt, textHints[i], StringComparison.OrdinalIgnoreCase) ||
                            txt.IndexOf(textHints[i], StringComparison.OrdinalIgnoreCase) >= 0)
                        {
                            found = child;
                            return false;
                        }
                    }
                }
                return true;
            }, IntPtr.Zero);
            return found;
        }

        private static IntPtr FindChildByClass(IntPtr parent, string classSubstring)
        {
            IntPtr found = IntPtr.Zero;
            EnumChildWindows(parent, delegate(IntPtr child, IntPtr lParam)
            {
                string cls = GetWindowClass(child);
                if (cls.IndexOf(classSubstring, StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    found = child;
                    return false;
                }
                return true;
            }, IntPtr.Zero);
            return found;
        }

        private static IntPtr FindBestMainWindow(uint pid)
        {
            List<IntPtr> wins = GetProcessVisibleWindows(pid);
            for (int i = 0; i < wins.Count; i++)
            {
                string t = GetText(wins[i]);
                if (t.IndexOf("NCS", StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    return wins[i];
                }
            }
            return wins.Count > 0 ? wins[0] : IntPtr.Zero;
        }

        private static List<IntPtr> GetProcessVisibleWindows(uint pid)
        {
            List<IntPtr> list = new List<IntPtr>();
            EnumWindows(delegate(IntPtr hWnd, IntPtr lParam)
            {
                if (!IsEffectivelyVisible(hWnd)) return true;
                uint wPid;
                GetWindowThreadProcessId(hWnd, out wPid);
                if (wPid == pid)
                {
                    list.Add(hWnd);
                }
                return true;
            }, IntPtr.Zero);
            return list;
        }

        private static string CollectWindowText(IntPtr hWnd)
        {
            StringBuilder sb = new StringBuilder();
            string title = GetText(hWnd);
            if (!string.IsNullOrEmpty(title))
            {
                sb.AppendLine(title);
            }
            EnumChildWindows(hWnd, delegate(IntPtr child, IntPtr lParam)
            {
                string cls = GetWindowClass(child);
                // Skip ListBox items to prevent unrelated choices from polluting snapshot.
                if (cls.IndexOf("LISTBOX", StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    return true;
                }
                string t = GetText(child);
                if (!string.IsNullOrEmpty(t))
                {
                    sb.AppendLine(t);
                }
                return true;
            }, IntPtr.Zero);
            return sb.ToString();
        }

        private static string GetText(IntPtr hWnd)
        {
            int len = GetWindowTextLength(hWnd);
            if (len <= 0) return "";
            StringBuilder sb = new StringBuilder(len + 4);
            GetWindowText(hWnd, sb, sb.Capacity);
            return sb.ToString();
        }

        private static string GetWindowClass(IntPtr hWnd)
        {
            StringBuilder sb = new StringBuilder(128);
            GetClassName(hWnd, sb, sb.Capacity);
            return sb.ToString();
        }

        private static bool MatchesAny(string text, string[] hints)
        {
            if (string.IsNullOrEmpty(text)) return false;
            for (int i = 0; i < hints.Length; i++)
            {
                if (text.IndexOf(hints[i], StringComparison.OrdinalIgnoreCase) >= 0)
                {
                    return true;
                }
            }
            return false;
        }

        private static string CompactSnippet(string text)
        {
            if (string.IsNullOrEmpty(text)) return "(空)";
            string s = text.Replace("\r", " ").Replace("\n", " | ").Trim();
            if (s.Length > 140) s = s.Substring(0, 140) + "...";
            return s;
        }
    }
}
