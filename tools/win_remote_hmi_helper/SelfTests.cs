using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Text;
using System.Threading;
using System.Windows.Forms;

namespace BmwCicRemoteHmiHelper
{
    public static class SelfTests
    {
        private const string SampleCicTrcTemplate =
            "TEXTKUERZUNG\r\n" +
            "\taktiv\r\n" +
            "ALTERNATIV_ROUTEN\r\n" +
            "\taktiv\r\n" +
            "LEGAL_DISCLAIMER_TIME\r\n" +
            "\tld_mit_timeout\r\n" +
            "SPEEDLOCK_X_KMH_MAX\r\n" +
            "\t3_kmh\r\n" +
            "NAVI_VARIANTE\r\n" +
            "\tece\r\n" +
            "REMOTE_HMI\r\n" +
            "\t{0}\r\n" +
            "CDMM_USB_AUDIO\r\n" +
            "\taktiv\r\n";

        private const string SampleCasTrc =
            "KOMFORTSCHLIESSUNG_FB\r\n" +
            "\taktiv\r\n" +
            "ER_KEYOUT_AUTOVR\r\n" +
            "\tnicht_aktiv\r\n" +
            "ANLAESSERSPERRE_KLR\r\n" +
            "\taktiv\r\n";

        private const string SampleFrmTrc =
            "PWM_RL_BL_1_FKT_SL\r\n" +
            "\twert_01\r\n" +
            "WELCOMELIGHT_ENABLE\r\n" +
            "\taktiv\r\n" +
            "REMOTE_HMI\r\n" +
            "\tnicht_aktiv\r\n";

        public static int RunAll(string logPath)
        {
            List<string> lines = new List<string>();
            int passed = 0;
            int failed = 0;
            string tempRoot = Path.Combine(Path.GetTempPath(), "bmw_remote_hmi_test_" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(tempRoot);

            try
            {
                RunOne("1. CIC nicht_aktiv parse, single-line diff, backup, restore & clear .MAN", ref passed, ref failed, lines, delegate
                {
                    string work = Path.Combine(tempRoot, "t1");
                    string bak = Path.Combine(work, "backups");
                    Directory.CreateDirectory(work);
                    string trc = Path.Combine(work, "FSW_PSW.TRC");
                    string man = Path.Combine(work, "FSW_PSW.MAN");
                    string content = string.Format(SampleCicTrcTemplate, "nicht_aktiv");
                    File.WriteAllText(trc, content, TracePatcher.TraceEncoding);

                    PatchResult pr = TracePatcher.PatchFileToMan(trc, man, bak, "aktiv", true);
                    Assert(pr.Ok && !pr.AlreadyAtTarget, "Patch failed: " + pr.Message);
                    Assert(File.Exists(pr.BackupTrcPath), "Backup TRC not created");
                    string err;
                    Assert(TracePatcher.VerifyManMatchesSingleRemoteHmiChange(trc, man, "aktiv", out err), "Verify failed: " + err);
                    string manText = File.ReadAllText(man, TracePatcher.TraceEncoding);
                    Assert(manText.Contains("\r\nREMOTE_HMI\r\n\taktiv\r\n"), "CRLF or tab indent not preserved");
                    Assert(manText.Split(new string[] { "\r\n" }, StringSplitOptions.None).Length ==
                           content.Split(new string[] { "\r\n" }, StringSplitOptions.None).Length, "Line count mismatch");

                    // Clear .MAN
                    TracePatcher.ClearManFile(work, bak);
                    Assert(new FileInfo(man).Length == 0, "MAN was not cleared to 0 bytes");

                    // Restore backup
                    PatchResult rr = TracePatcher.RestoreBackupToMan(pr.BackupTrcPath, work, out err);
                    Assert(rr.Ok, "Restore failed: " + err);
                    Assert(File.ReadAllText(man, TracePatcher.TraceEncoding) == content, "Restored MAN does not match original TRC");
                });

                RunOne("2. REMOTE_HMI already aktiv returns AlreadyAtTarget", ref passed, ref failed, lines, delegate
                {
                    string work = Path.Combine(tempRoot, "t2");
                    Directory.CreateDirectory(work);
                    string trc = Path.Combine(work, "FSW_PSW.TRC");
                    string man = Path.Combine(work, "FSW_PSW.MAN");
                    File.WriteAllText(trc, string.Format(SampleCicTrcTemplate, "aktiv"), TracePatcher.TraceEncoding);
                    PatchResult pr = TracePatcher.PatchFileToMan(trc, man, Path.Combine(work, "backups"), "aktiv", true);
                    Assert(pr.Ok && pr.AlreadyAtTarget, "Expected AlreadyAtTarget=true");
                    Assert(!File.Exists(man), "Should not create unnecessary MAN when already aktiv");
                });

                RunOne("3. REMOTE_HMI restricted patched cleanly to aktiv", ref passed, ref failed, lines, delegate
                {
                    string work = Path.Combine(tempRoot, "t3");
                    Directory.CreateDirectory(work);
                    string trc = Path.Combine(work, "FSW_PSW.TRC");
                    string man = Path.Combine(work, "FSW_PSW.MAN");
                    File.WriteAllText(trc, string.Format(SampleCicTrcTemplate, "restricted"), TracePatcher.TraceEncoding);
                    PatchResult pr = TracePatcher.PatchFileToMan(trc, man, Path.Combine(work, "backups"), "aktiv", true);
                    Assert(pr.Ok && pr.OldValue == "restricted" && pr.NewValue == "aktiv", "Restricted patch failed: " + pr.Message);
                });

                RunOne("4. Reject CAS & FRM traces lacking CIC fingerprints", ref passed, ref failed, lines, delegate
                {
                    TraceAnalysisResult aCas = TracePatcher.AnalyzeText(SampleCasTrc);
                    Assert(!aCas.Ok && !aCas.IsConfirmedCic, "CAS trace must be rejected");
                    TraceAnalysisResult aFrm = TracePatcher.AnalyzeText(SampleFrmTrc);
                    Assert(!aFrm.Ok && !aFrm.IsConfirmedCic, "FRM trace with decoy REMOTE_HMI must be rejected");
                });

                RunOne("5. Reject tampered MAN, empty TRC & corrupt TRC", ref passed, ref failed, lines, delegate
                {
                    string work = Path.Combine(tempRoot, "t5");
                    Directory.CreateDirectory(work);
                    string trc = Path.Combine(work, "FSW_PSW.TRC");
                    string man = Path.Combine(work, "FSW_PSW.MAN");
                    File.WriteAllText(trc, "", TracePatcher.TraceEncoding);
                    Assert(!TracePatcher.AnalyzeFile(trc).Ok, "Empty TRC must be rejected");
                    File.WriteAllText(trc, "  indented_only\r\n  garbage\r\n", TracePatcher.TraceEncoding);
                    Assert(!TracePatcher.AnalyzeFile(trc).Ok, "Corrupt TRC must be rejected");

                    // Tampered MAN (2 lines changed) must fail verify
                    File.WriteAllText(trc, string.Format(SampleCicTrcTemplate, "nicht_aktiv"), TracePatcher.TraceEncoding);
                    string tampered = string.Format(SampleCicTrcTemplate, "aktiv").Replace("TEXTKUERZUNG\r\n\taktiv", "TEXTKUERZUNG\r\n\tnicht_aktiv");
                    File.WriteAllText(man, tampered, TracePatcher.TraceEncoding);
                    string err;
                    Assert(!TracePatcher.VerifyManMatchesSingleRemoteHmiChange(trc, man, "aktiv", out err), "Tampered MAN must be rejected");
                });

                RunOne("6. OBD.INI and EDIABAS.INI idempotent sync with .bak backup", ref passed, ref failed, lines, delegate
                {
                    string ed = Path.Combine(tempRoot, "EDIABAS");
                    string bin = Path.Combine(ed, "BIN");
                    Directory.CreateDirectory(bin);
                    string obd = Path.Combine(bin, "OBD.INI");
                    string edi = Path.Combine(bin, "EDIABAS.INI");
                    File.WriteAllText(obd, "[OBD]\r\nPort=Com1\r\nHardware=STD:OBD\r\nRETRY=OFF\r\nTracelevel=0\r\n", TracePatcher.TraceEncoding);
                    File.WriteAllText(edi, "[Configuration]\r\nInterface = REMOTE\r\nSimulation = 0\r\n", TracePatcher.TraceEncoding);

                    IniSyncResult r1 = EnvManager.CheckAndSyncIni(ed, "COM5");
                    Assert(r1.Ok && r1.Changes.Count == 2 && r1.Backups.Count == 2, "First INI sync failed: " + r1.Message);
                    string obdAfter = File.ReadAllText(obd, TracePatcher.TraceEncoding);
                    Assert(EnvManager.ReadIniValue(obdAfter, "OBD", "Port") == "Com5", "Port mismatch");
                    Assert(EnvManager.ReadIniValue(obdAfter, "OBD", "Hardware") == "OBD", "Hardware mismatch");
                    Assert(EnvManager.ReadIniValue(obdAfter, "OBD", "RETRY") == "ON", "RETRY mismatch");
                    Assert(EnvManager.ReadIniValue(obdAfter, "OBD", "Tracelevel") == "0", "Unrelated key lost");
                    string ediAfter = File.ReadAllText(edi, TracePatcher.TraceEncoding);
                    Assert(EnvManager.ReadIniValue(ediAfter, "Configuration", "Interface") == "STD:OBD", "Interface mismatch");

                    IniSyncResult r2 = EnvManager.CheckAndSyncIni(ed, "COM5");
                    Assert(r2.Ok && r2.Changes.Count == 0 && r2.Backups.Count == 0, "Second sync must be idempotent");
                });

                RunOne("7. NcsAutomator simulated window: normal READ CIC (CODIERDATEN_LESEN)", ref passed, ref failed, lines, delegate
                {
                    string work = Path.Combine(tempRoot, "t7");
                    Directory.CreateDirectory(work);
                    using (SimNcsHarness h = new SimNcsHarness(SimMode.Normal, "CIC", "CODIERDATEN_LESEN", work))
                    {
                        NcsAutomator auto = new NcsAutomator();
                        NcsAutomationOptions opt = h.BuildOptions(work, "MANIP_CIC.PFL");
                        NcsAutomationResult res = auto.RunAutoReadCic(opt);
                        Assert(res.Ok, "Expected read OK, got: " + res.Message);
                        Assert(h.ExecuteClickCount == 1, "Expected ExecuteClickCount=1, got " + h.ExecuteClickCount);
                        Assert(h.LastSelectedEcu == "CIC", "Expected CIC selected, got " + h.LastSelectedEcu);
                        Assert(h.LastSelectedJob == "CODIERDATEN_LESEN", "Expected CODIERDATEN_LESEN");
                    }
                });

                RunOne("8. NcsAutomator simulated window: normal WRITE CIC (SG_CODIEREN)", ref passed, ref failed, lines, delegate
                {
                    string work = Path.Combine(tempRoot, "t8");
                    Directory.CreateDirectory(work);
                    string trc = Path.Combine(work, "FSW_PSW.TRC");
                    string man = Path.Combine(work, "FSW_PSW.MAN");
                    File.WriteAllText(trc, string.Format(SampleCicTrcTemplate, "nicht_aktiv"), TracePatcher.TraceEncoding);
                    PatchResult pr = TracePatcher.PatchFileToMan(trc, man, Path.Combine(work, "backups"), "aktiv", true);
                    Assert(pr.Ok, "Patch prep failed");

                    using (SimNcsHarness h = new SimNcsHarness(SimMode.Normal, "CIC", "SG_CODIEREN", work))
                    {
                        NcsAutomator auto = new NcsAutomator();
                        NcsAutomationOptions opt = h.BuildOptions(work, "MANIP_CIC.PFL");
                        NcsAutomationResult res = auto.RunAutoWriteCic(opt);
                        Assert(res.Ok, "Expected write OK, got: " + res.Message);
                        Assert(h.ExecuteClickCount == 1, "Expected ExecuteClickCount=1, got " + h.ExecuteClickCount);
                        Assert(h.LastSelectedEcu == "CIC" && h.LastSelectedJob == "SG_CODIEREN", "Wrong ECU/job executed");
                    }
                });

                RunOne("9. NcsAutomator hard lock: FRM/CAS mismatch stops before Execute (clicks==0)", ref passed, ref failed, lines, delegate
                {
                    string work = Path.Combine(tempRoot, "t9");
                    Directory.CreateDirectory(work);
                    string trc = Path.Combine(work, "FSW_PSW.TRC");
                    string man = Path.Combine(work, "FSW_PSW.MAN");
                    File.WriteAllText(trc, string.Format(SampleCicTrcTemplate, "nicht_aktiv"), TracePatcher.TraceEncoding);
                    TracePatcher.PatchFileToMan(trc, man, Path.Combine(work, "backups"), "aktiv", true);

                    using (SimNcsHarness h = new SimNcsHarness(SimMode.ForceWrongEcuLabel, "FRM", "SG_CODIEREN", work))
                    {
                        NcsAutomator auto = new NcsAutomator();
                        NcsAutomationOptions opt = h.BuildOptions(work, "MANIP_CIC.PFL");
                        NcsAutomationResult res = auto.RunAutoWriteCic(opt);
                        Assert(!res.Ok && res.SafetyLockTripped, "Expected safety lock trip for FRM, got: " + res.Message);
                        Assert(h.ExecuteClickCount == 0, "Execute must NOT be clicked when ECU=FRM!");
                    }
                });

                RunOne("10. NcsAutomator hard locks: SG_RESET, COAPI-2020 popup & Factory profile (clicks==0)", ref passed, ref failed, lines, delegate
                {
                    string work = Path.Combine(tempRoot, "t10");
                    Directory.CreateDirectory(work);
                    string trc = Path.Combine(work, "FSW_PSW.TRC");
                    string man = Path.Combine(work, "FSW_PSW.MAN");
                    File.WriteAllText(trc, string.Format(SampleCicTrcTemplate, "nicht_aktiv"), TracePatcher.TraceEncoding);
                    TracePatcher.PatchFileToMan(trc, man, Path.Combine(work, "backups"), "aktiv", true);

                    // 10a. SG_RESET job mismatch
                    using (SimNcsHarness h1 = new SimNcsHarness(SimMode.ForceWrongJobLabel, "CIC", "SG_RESET", work))
                    {
                        NcsAutomator auto = new NcsAutomator();
                        NcsAutomationResult res1 = auto.RunAutoWriteCic(h1.BuildOptions(work, "MANIP_CIC.PFL"));
                        Assert(!res1.Ok && res1.SafetyLockTripped && h1.ExecuteClickCount == 0, "SG_RESET must be blocked: " + res1.Message);
                    }

                    // 10b. COAPI-2020 error popup
                    using (SimNcsHarness h2 = new SimNcsHarness(SimMode.ShowErrorPopup, "CIC", "SG_CODIEREN", work))
                    {
                        NcsAutomator auto = new NcsAutomator();
                        NcsAutomationResult res2 = auto.RunAutoWriteCic(h2.BuildOptions(work, "MANIP_CIC.PFL"));
                        Assert(!res2.Ok && res2.SafetyLockTripped && h2.ExecuteClickCount == 0, "COAPI-2020 popup must abort: " + res2.Message);
                    }

                    // 10c. Factory profile blocked immediately
                    using (SimNcsHarness h3 = new SimNcsHarness(SimMode.Normal, "CIC", "SG_CODIEREN", work))
                    {
                        NcsAutomator auto = new NcsAutomator();
                        NcsAutomationResult res3 = auto.RunAutoWriteCic(h3.BuildOptions(work, "Factory_Default.PFL"));
                        Assert(!res3.Ok && res3.SafetyLockTripped && h3.ExecuteClickCount == 0, "Factory profile must be blocked: " + res3.Message);
                    }
                });
            }
            finally
            {
                try { Directory.Delete(tempRoot, true); } catch { }
            }

            string summary = string.Format("SUMMARY: passed={0} failed={1}", passed, failed);
            lines.Add(summary);
            if (!string.IsNullOrEmpty(logPath))
            {
                string dir = Path.GetDirectoryName(logPath);
                if (!string.IsNullOrEmpty(dir) && !Directory.Exists(dir)) Directory.CreateDirectory(dir);
                File.WriteAllLines(logPath, lines.ToArray(), Encoding.UTF8);
            }
            return failed == 0 ? 0 : 1;
        }

        private static void RunOne(string name, ref int passed, ref int failed, List<string> lines, Action body)
        {
            try
            {
                body();
                passed++;
                lines.Add("[PASS] " + name);
            }
            catch (Exception ex)
            {
                failed++;
                lines.Add("[FAIL] " + name + " -> " + ex.Message);
            }
        }

        private static void Assert(bool cond, string msg)
        {
            if (!cond)
            {
                throw new InvalidOperationException(msg);
            }
        }

        private enum SimMode
        {
            Normal,
            ForceWrongEcuLabel,
            ForceWrongJobLabel,
            ShowErrorPopup
        }

        private sealed class SimNcsHarness : IDisposable
        {
            private readonly SimMode _mode;
            private readonly string _expectedEcu;
            private readonly string _expectedJob;
            private Thread _uiThread;
            private Form _mainForm;
            private Form _errForm;
            private Label _lblEcu;
            private Label _lblJob;
            private Label _lblStatus;
            private ManualResetEvent _ready = new ManualResetEvent(false);
            private IntPtr _mainHwnd = IntPtr.Zero;

            public volatile int ExecuteClickCount;
            public string LastSelectedEcu = "";
            public string LastSelectedJob = "";

            public SimNcsHarness(SimMode mode, string expectedEcu, string expectedJob, string workDir)
            {
                _mode = mode;
                _expectedEcu = expectedEcu;
                _expectedJob = expectedJob;

                _uiThread = new Thread(RunUi);
                _uiThread.SetApartmentState(ApartmentState.STA);
                _uiThread.IsBackground = true;
                _uiThread.Start();
                if (!_ready.WaitOne(10000))
                {
                    throw new TimeoutException("SimNcsHarness UI thread failed to start");
                }
            }

            public NcsAutomationOptions BuildOptions(string workDir, string profile)
            {
                NcsAutomationOptions opt = new NcsAutomationOptions();
                opt.Chassis = "E89";
                opt.FaSourceEcu = "CAS";
                opt.WorkDir = workDir;
                opt.ProfileName = profile;
                opt.TargetMainWindow = _mainHwnd;
                opt.StepTimeoutMs = 4000;
                opt.JobTimeoutMs = 4000;
                opt.PollIntervalMs = 40;
                return opt;
            }

            private void RunUi()
            {
                _mainForm = new Form();
                _mainForm.Text = "NCS-Expertentool (SIM)";
                _mainForm.Size = new Size(420, 260);
                _mainForm.StartPosition = FormStartPosition.Manual;
                _mainForm.Location = new Point(-2000, -2000);
                _mainForm.ShowInTaskbar = false;

                _lblEcu = new Label();
                _lblEcu.Location = new Point(12, 12);
                _lblEcu.Size = new Size(360, 22);
                _lblEcu.Text = _mode == SimMode.ForceWrongEcuLabel ? "SG: FRM" : "SG: NONE";

                _lblJob = new Label();
                _lblJob.Location = new Point(12, 38);
                _lblJob.Size = new Size(360, 22);
                _lblJob.Text = _mode == SimMode.ForceWrongJobLabel ? "JOB: SG_RESET" : "JOB: NONE";

                _lblStatus = new Label();
                _lblStatus.Location = new Point(12, 64);
                _lblStatus.Size = new Size(360, 22);
                _lblStatus.Text = "Ready";

                Button btnF4 = new Button();
                btnF4.Text = "Process ECU";
                btnF4.Location = new Point(12, 100);
                btnF4.Size = new Size(110, 30);
                btnF4.Click += delegate
                {
                    ShowListDialog("Choose ECU", new string[] { "CAS", "FRM", "CIC", "KOMBI" }, delegate(string picked)
                    {
                        LastSelectedEcu = picked;
                        if (_mode != SimMode.ForceWrongEcuLabel)
                        {
                            _lblEcu.Text = "SG: " + picked;
                        }
                    });
                };

                Button btnF2 = new Button();
                btnF2.Text = "Change job";
                btnF2.Location = new Point(132, 100);
                btnF2.Size = new Size(110, 30);
                btnF2.Click += delegate
                {
                    ShowListDialog("Choose job", new string[] { "CODIERDATEN_LESEN", "SG_CODIEREN", "SG_RESET" }, delegate(string picked)
                    {
                        LastSelectedJob = picked;
                        if (_mode != SimMode.ForceWrongJobLabel)
                        {
                            _lblJob.Text = "JOB: " + picked;
                        }
                    });
                };

                Button btnF3 = new Button();
                btnF3.Text = "Execute job";
                btnF3.Location = new Point(252, 100);
                btnF3.Size = new Size(110, 30);
                btnF3.Click += delegate
                {
                    ExecuteClickCount++;
                    _lblStatus.Text = "Coding ended";
                };

                _mainForm.Controls.AddRange(new Control[] { _lblEcu, _lblJob, _lblStatus, btnF4, btnF2, btnF3 });

                if (_mode == SimMode.ForceWrongEcuLabel)
                {
                    _lblEcu.Text = "SG: " + _expectedEcu;
                    _lblJob.Text = "JOB: " + _expectedJob;
                }
                else if (_mode == SimMode.ForceWrongJobLabel)
                {
                    _lblEcu.Text = "SG: " + _expectedEcu;
                    _lblJob.Text = "JOB: " + _expectedJob;
                }

                _mainForm.Shown += delegate
                {
                    _mainHwnd = _mainForm.Handle;
                    if (_mode == SimMode.ShowErrorPopup)
                    {
                        _errForm = new Form();
                        _errForm.Text = "Error";
                        _errForm.Size = new Size(300, 140);
                        _errForm.Location = new Point(-2000, -1700);
                        _errForm.ShowInTaskbar = false;
                        Label el = new Label();
                        el.Dock = DockStyle.Fill;
                        el.Text = "COAPI-2020: no response from ECU";
                        _errForm.Controls.Add(el);
                        _errForm.Show();
                    }
                    _ready.Set();
                };

                Application.Run(_mainForm);
            }

            private void ShowListDialog(string title, string[] items, Action<string> onOk)
            {
                Form dlg = new Form();
                dlg.Text = title;
                dlg.Size = new Size(260, 220);
                dlg.Location = new Point(-1950, -1950);
                dlg.ShowInTaskbar = false;

                ListBox lb = new ListBox();
                lb.Location = new Point(12, 12);
                lb.Size = new Size(220, 120);
                for (int i = 0; i < items.Length; i++) lb.Items.Add(items[i]);

                Button ok = new Button();
                ok.Text = "OK";
                ok.Location = new Point(80, 142);
                ok.Size = new Size(80, 28);
                ok.Click += delegate
                {
                    string picked = "";
                    if (lb.SelectedIndex >= 0 && lb.SelectedIndex < lb.Items.Count)
                    {
                        picked = lb.Items[lb.SelectedIndex].ToString();
                    }
                    else if (lb.SelectedItem != null)
                    {
                        picked = lb.SelectedItem.ToString();
                    }
                    onOk(picked);
                    dlg.Close();
                };

                dlg.Controls.Add(lb);
                dlg.Controls.Add(ok);
                dlg.Show();
            }

            public void Dispose()
            {
                try
                {
                    if (_mainForm != null && _mainForm.IsHandleCreated && !_mainForm.IsDisposed)
                    {
                        _mainForm.Invoke(new Action(delegate
                        {
                            if (_errForm != null && !_errForm.IsDisposed) _errForm.Close();
                            _mainForm.Close();
                        }));
                    }
                }
                catch { }
                try
                {
                    if (_uiThread != null && _uiThread.IsAlive)
                    {
                        _uiThread.Join(2000);
                    }
                }
                catch { }
                try { _ready.Close(); } catch { }
            }
        }
    }
}
