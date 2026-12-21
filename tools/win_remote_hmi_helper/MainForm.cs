using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.Windows.Forms;

namespace BmwCicRemoteHmiHelper
{
    public sealed class MainForm : Form
    {
        private bool _isChinese = true;
        private readonly NcsAutomator _automator = new NcsAutomator();
        private FileSystemWatcher _trcWatcher;
        private System.Windows.Forms.Timer _reloadTimer;
        private List<SerialPortInfo> _ports = new List<SerialPortInfo>();
        private List<ProfileInfo> _profiles = new List<ProfileInfo>();
        private string _currentTrcPath = "";
        private string _lastBackupTrcPath = "";
        private TraceAnalysisResult _lastAnalysis;
        private bool _busy;

        // Controls
        private Label _lblBanner;
        private Button _btnLang;

        // Group 1: Env
        private GroupBox _grpEnv;
        private Label _lblEdiabas;
        private TextBox _txtEdiabas;
        private Label _lblNcs;
        private TextBox _txtNcs;
        private Label _lblCom;
        private ComboBox _cmbCom;
        private Button _btnRefreshEnv;
        private Button _btnFixEnv;
        private Button _btnRestartAdmin;
        private Label _lblEnvStatus;

        // Group 2: Safe Semi-Auto
        private GroupBox _grpWork;
        private Label _lblChassis;
        private ComboBox _cmbChassis;
        private Label _lblFa;
        private ComboBox _cmbFa;
        private Label _lblProfile;
        private ComboBox _cmbProfile;
        private CheckBox _chkProfileConfirmed;
        private Label _lblRemoteBadge;
        private Label _lblCicValidation;
        private TextBox _txtDiff;
        private Button _btnLoadTrc;
        private Button _btnGenMan;
        private Button _btnClearMan;
        private Button _btnRestoreBak;
        private Button _btnOpenNcs;
        private Button _btnProfileGuide;

        // Group 3: Auto NCS
        private GroupBox _grpAuto;
        private Button _btnAutoRead;
        private Button _btnAutoWrite;
        private Button _btnAbort;
        private Label _lblAutoNote;

        // Group 4: Log
        private GroupBox _grpLog;
        private TextBox _txtLog;

        public MainForm()
        {
            _automator.OnLog = delegate(string msg)
            {
                AppendLog(msg);
            };

            BuildUi();
            ApplyLanguage();
            InitReloadTimer();
            RefreshEnvironment();
            TryStartWatcher();
            TryLoadDefaultTrc();
        }

        private void BuildUi()
        {
            Text = "BMW E-Series CIC REMOTE_HMI Helper (NCS Expert)";
            StartPosition = FormStartPosition.CenterScreen;
            Size = new Size(880, 760);
            MinimumSize = new Size(820, 700);
            Font = new Font("Microsoft YaHei UI", 9f);

            // Top banner
            Panel topPanel = new Panel();
            topPanel.Dock = DockStyle.Top;
            topPanel.Height = 50;
            topPanel.BackColor = Color.FromArgb(255, 244, 214);
            topPanel.Padding = new Padding(10, 8, 10, 6);

            _lblBanner = new Label();
            _lblBanner.Dock = DockStyle.Fill;
            _lblBanner.ForeColor = Color.FromArgb(110, 62, 0);
            _lblBanner.Font = new Font(Font.FontFamily, 9f, FontStyle.Bold);
            _lblBanner.TextAlign = ContentAlignment.MiddleLeft;

            _btnLang = new Button();
            _btnLang.Dock = DockStyle.Right;
            _btnLang.Width = 96;
            _btnLang.Click += delegate
            {
                _isChinese = !_isChinese;
                ApplyLanguage();
            };

            topPanel.Controls.Add(_lblBanner);
            topPanel.Controls.Add(_btnLang);

            // Group 1: Env
            _grpEnv = new GroupBox();
            _grpEnv.Location = new Point(12, 58);
            _grpEnv.Size = new Size(840, 128);
            _grpEnv.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;

            _lblEdiabas = new Label();
            _lblEdiabas.Location = new Point(14, 26);
            _lblEdiabas.Size = new Size(86, 22);
            _txtEdiabas = new TextBox();
            _txtEdiabas.Location = new Point(102, 23);
            _txtEdiabas.Size = new Size(180, 24);
            _txtEdiabas.Text = @"C:\EDIABAS";

            _lblNcs = new Label();
            _lblNcs.Location = new Point(296, 26);
            _lblNcs.Size = new Size(92, 22);
            _txtNcs = new TextBox();
            _txtNcs.Location = new Point(390, 23);
            _txtNcs.Size = new Size(185, 24);
            _txtNcs.Text = @"C:\NCSEXPER";
            _txtNcs.Leave += delegate { TryStartWatcher(); };

            _lblCom = new Label();
            _lblCom.Location = new Point(14, 58);
            _lblCom.Size = new Size(86, 22);
            _cmbCom = new ComboBox();
            _cmbCom.Location = new Point(102, 55);
            _cmbCom.Size = new Size(473, 24);
            _cmbCom.DropDownStyle = ComboBoxStyle.DropDownList;

            _btnRefreshEnv = new Button();
            _btnRefreshEnv.Location = new Point(590, 21);
            _btnRefreshEnv.Size = new Size(112, 28);
            _btnRefreshEnv.Click += delegate { RefreshEnvironment(); TryStartWatcher(); };

            _btnFixEnv = new Button();
            _btnFixEnv.Location = new Point(590, 53);
            _btnFixEnv.Size = new Size(235, 28);
            _btnFixEnv.Click += delegate { FixLatencyAndIni(); };

            _btnRestartAdmin = new Button();
            _btnRestartAdmin.Location = new Point(710, 21);
            _btnRestartAdmin.Size = new Size(115, 28);
            _btnRestartAdmin.Click += delegate { RestartAsAdmin(); };

            _lblEnvStatus = new Label();
            _lblEnvStatus.Location = new Point(14, 88);
            _lblEnvStatus.Size = new Size(812, 34);
            _lblEnvStatus.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
            _lblEnvStatus.ForeColor = Color.FromArgb(40, 40, 40);

            _grpEnv.Controls.AddRange(new Control[]
            {
                _lblEdiabas, _txtEdiabas, _lblNcs, _txtNcs,
                _lblCom, _cmbCom, _btnRefreshEnv, _btnFixEnv, _btnRestartAdmin, _lblEnvStatus
            });

            // Group 2: Safe Semi-Auto
            _grpWork = new GroupBox();
            _grpWork.Location = new Point(12, 194);
            _grpWork.Size = new Size(840, 260);
            _grpWork.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;

            _lblChassis = new Label();
            _lblChassis.Location = new Point(14, 26);
            _lblChassis.Size = new Size(56, 22);
            _cmbChassis = new ComboBox();
            _cmbChassis.Location = new Point(72, 23);
            _cmbChassis.Size = new Size(240, 24);
            _cmbChassis.DropDownStyle = ComboBoxStyle.DropDownList;
            _cmbChassis.Items.AddRange(new object[]
            {
                "E89 (E81/82/87/88/90/91/92/93/84)",
                "E60 (E60/61/63/64)",
                "E70 (E70/71)"
            });
            _cmbChassis.SelectedIndex = 0;

            _lblFa = new Label();
            _lblFa.Location = new Point(322, 26);
            _lblFa.Size = new Size(56, 22);
            _cmbFa = new ComboBox();
            _cmbFa.Location = new Point(380, 23);
            _cmbFa.Size = new Size(84, 24);
            _cmbFa.DropDownStyle = ComboBoxStyle.DropDownList;
            _cmbFa.Items.AddRange(new object[] { "CAS", "FRM", "NFRM", "LMA" });
            _cmbFa.SelectedIndex = 0;

            _lblProfile = new Label();
            _lblProfile.Location = new Point(474, 26);
            _lblProfile.Size = new Size(64, 22);
            _cmbProfile = new ComboBox();
            _cmbProfile.Location = new Point(540, 23);
            _cmbProfile.Size = new Size(286, 24);
            _cmbProfile.DropDownStyle = ComboBoxStyle.DropDownList;
            _cmbProfile.SelectedIndexChanged += delegate { OnProfileSelectionChanged(); };

            _chkProfileConfirmed = new CheckBox();
            _chkProfileConfirmed.Location = new Point(14, 52);
            _chkProfileConfirmed.Size = new Size(560, 22);

            _lblRemoteBadge = new Label();
            _lblRemoteBadge.Location = new Point(590, 50);
            _lblRemoteBadge.Size = new Size(236, 26);
            _lblRemoteBadge.TextAlign = ContentAlignment.MiddleCenter;
            _lblRemoteBadge.Font = new Font(Font.FontFamily, 9.5f, FontStyle.Bold);
            _lblRemoteBadge.BackColor = Color.Gainsboro;
            _lblRemoteBadge.BorderStyle = BorderStyle.FixedSingle;

            _lblCicValidation = new Label();
            _lblCicValidation.Location = new Point(14, 79);
            _lblCicValidation.Size = new Size(812, 22);
            _lblCicValidation.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;

            _txtDiff = new TextBox();
            _txtDiff.Location = new Point(14, 104);
            _txtDiff.Size = new Size(812, 104);
            _txtDiff.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;
            _txtDiff.Multiline = true;
            _txtDiff.ReadOnly = true;
            _txtDiff.ScrollBars = ScrollBars.Both;
            _txtDiff.WordWrap = false;
            _txtDiff.Font = new Font("Consolas", 9f);
            _txtDiff.BackColor = Color.FromArgb(248, 249, 250);

            _btnLoadTrc = new Button();
            _btnLoadTrc.Location = new Point(14, 216);
            _btnLoadTrc.Size = new Size(134, 32);
            _btnLoadTrc.Click += delegate { ManualLoadTrc(); };

            _btnGenMan = new Button();
            _btnGenMan.Location = new Point(156, 216);
            _btnGenMan.Size = new Size(188, 32);
            _btnGenMan.BackColor = Color.FromArgb(215, 238, 255);
            _btnGenMan.Click += delegate { GenerateManAktiv(); };

            _btnClearMan = new Button();
            _btnClearMan.Location = new Point(352, 216);
            _btnClearMan.Size = new Size(168, 32);
            _btnClearMan.Click += delegate { ClearManNow(); };

            _btnRestoreBak = new Button();
            _btnRestoreBak.Location = new Point(528, 216);
            _btnRestoreBak.Size = new Size(124, 32);
            _btnRestoreBak.Click += delegate { RestoreBackupNow(); };

            _btnOpenNcs = new Button();
            _btnOpenNcs.Location = new Point(660, 216);
            _btnOpenNcs.Size = new Size(82, 32);
            _btnOpenNcs.Click += delegate { OpenNcsExpert(); };

            _btnProfileGuide = new Button();
            _btnProfileGuide.Location = new Point(748, 216);
            _btnProfileGuide.Size = new Size(78, 32);
            _btnProfileGuide.Click += delegate { ShowProfileGuide(); };

            _grpWork.Controls.AddRange(new Control[]
            {
                _lblChassis, _cmbChassis, _lblFa, _cmbFa, _lblProfile, _cmbProfile,
                _chkProfileConfirmed, _lblRemoteBadge, _lblCicValidation, _txtDiff,
                _btnLoadTrc, _btnGenMan, _btnClearMan, _btnRestoreBak, _btnOpenNcs, _btnProfileGuide
            });

            // Group 3: Auto NCS
            _grpAuto = new GroupBox();
            _grpAuto.Location = new Point(12, 462);
            _grpAuto.Size = new Size(840, 82);
            _grpAuto.Anchor = AnchorStyles.Top | AnchorStyles.Left | AnchorStyles.Right;

            _btnAutoRead = new Button();
            _btnAutoRead.Location = new Point(14, 24);
            _btnAutoRead.Size = new Size(214, 34);
            _btnAutoRead.Click += delegate { StartAutoRead(); };

            _btnAutoWrite = new Button();
            _btnAutoWrite.Location = new Point(238, 24);
            _btnAutoWrite.Size = new Size(236, 34);
            _btnAutoWrite.BackColor = Color.FromArgb(255, 228, 210);
            _btnAutoWrite.Click += delegate { StartAutoWrite(); };

            _btnAbort = new Button();
            _btnAbort.Location = new Point(484, 24);
            _btnAbort.Size = new Size(134, 34);
            _btnAbort.BackColor = Color.FromArgb(255, 210, 210);
            _btnAbort.Enabled = false;
            _btnAbort.Click += delegate { _automator.RequestAbort(); };

            _lblAutoNote = new Label();
            _lblAutoNote.Location = new Point(628, 20);
            _lblAutoNote.Size = new Size(198, 52);
            _lblAutoNote.ForeColor = Color.FromArgb(80, 80, 80);

            _grpAuto.Controls.AddRange(new Control[]
            {
                _btnAutoRead, _btnAutoWrite, _btnAbort, _lblAutoNote
            });

            // Group 4: Log
            _grpLog = new GroupBox();
            _grpLog.Location = new Point(12, 552);
            _grpLog.Size = new Size(840, 158);
            _grpLog.Anchor = AnchorStyles.Top | AnchorStyles.Bottom | AnchorStyles.Left | AnchorStyles.Right;

            _txtLog = new TextBox();
            _txtLog.Dock = DockStyle.Fill;
            _txtLog.Multiline = true;
            _txtLog.ReadOnly = true;
            _txtLog.ScrollBars = ScrollBars.Vertical;
            _txtLog.Font = new Font("Consolas", 8.5f);
            _grpLog.Controls.Add(_txtLog);

            Controls.Add(topPanel);
            Controls.Add(_grpEnv);
            Controls.Add(_grpWork);
            Controls.Add(_grpAuto);
            Controls.Add(_grpLog);

            KeyPreview = true;
            KeyDown += delegate(object sender, KeyEventArgs e)
            {
                if (e.KeyCode == Keys.Escape && _busy)
                {
                    _automator.RequestAbort();
                }
            };
        }

        private void ApplyLanguage()
        {
            if (_isChinese)
            {
                Text = "BMW E系 CIC REMOTE_HMI 激活助手（基于 NCS Expert）";
                _lblBanner.Text = "仅适用于宝马 E 系 CIC + K+DCAN 线（需已安装 BMW Standard Tools / NCS Expert + SP-Daten）。\r\nF 系 CIC 请使用 ENET 网线 + BimmerCode / E-Sys，切勿用 K+DCAN 线写入！";
                _btnLang.Text = "English";
                _grpEnv.Text = "1. 环境一键体检与 K+DCAN 串口配置";
                _lblEdiabas.Text = "EDIABAS 目录:";
                _lblNcs.Text = "NCSEXPER 目录:";
                _lblCom.Text = "K+DCAN 串口:";
                _btnRefreshEnv.Text = "刷新体检";
                _btnFixEnv.Text = "设为 1ms 并同步 OBD/EDIABAS.INI";
                _btnRestartAdmin.Text = "以管理员重启";
                _grpWork.Text = "2. 安全半自动闭环（推荐主流程：严格单行 Diff + 自动备份 + 防污染清零）";
                _lblChassis.Text = "底盘:";
                _lblFa.Text = "FA 读取:";
                _lblProfile.Text = "Profile:";
                _chkProfileConfirmed.Text = "我已确认所选 Profile 已勾选 FSW_PSW.MAN 写入（非出厂恢复/只读 Profile）";
                _btnLoadTrc.Text = "手动加载 .TRC";
                _btnGenMan.Text = "① 生成 FSW_PSW.MAN (仅改1行)";
                _btnClearMan.Text = "② 写完清零 .MAN (防污染)";
                _btnRestoreBak.Text = "恢复备份 .MAN";
                _btnOpenNcs.Text = "打开 NCS";
                _btnProfileGuide.Text = "Profile指引";
                _grpAuto.Text = "3. NCS Expert 窗口强校验自动操作（锁死仅限 CIC 模块，不匹配即急停）";
                _btnAutoRead.Text = "自动读取 CIC 编码 (只读)";
                _btnAutoWrite.Text = "自动写入 CIC (四重硬锁)";
                _btnAbort.Text = "紧急停止 (ESC)";
                _lblAutoNote.Text = "全程采用句柄级 Win32 消息；\r\n写入前强校验模块/Job/MAN单行；\r\n发现错误弹窗立刻急停。";
                _grpLog.Text = "4. 运行日志";
            }
            else
            {
                Text = "BMW E-Series CIC REMOTE_HMI Helper (NCS Expert)";
                _lblBanner.Text = "For BMW E-series CIC + K+DCAN cable ONLY (requires BMW Standard Tools / NCS Expert + SP-Daten).\r\nFor F-series CIC, use ENET cable + BimmerCode / E-Sys.";
                _btnLang.Text = "简体中文";
                _grpEnv.Text = "1. Environment Check & K+DCAN Serial Setup";
                _lblEdiabas.Text = "EDIABAS Dir:";
                _lblNcs.Text = "NCSEXPER Dir:";
                _lblCom.Text = "K+DCAN Port:";
                _btnRefreshEnv.Text = "Refresh";
                _btnFixEnv.Text = "Set 1ms & Sync OBD/EDIABAS.INI";
                _btnRestartAdmin.Text = "Run as Admin";
                _grpWork.Text = "2. Safe Semi-Auto Workflow (Strict 1-Line Diff + Backup + .MAN Clear)";
                _lblChassis.Text = "Chassis:";
                _lblFa.Text = "FA ECU:";
                _lblProfile.Text = "Profile:";
                _chkProfileConfirmed.Text = "I confirm the selected Profile enables FSW_PSW.MAN manipulation (not Factory/Read-Only)";
                _btnLoadTrc.Text = "Load .TRC";
                _btnGenMan.Text = "1. Build FSW_PSW.MAN (1 line)";
                _btnClearMan.Text = "2. Clear .MAN (Zero bytes)";
                _btnRestoreBak.Text = "Restore Backup";
                _btnOpenNcs.Text = "Open NCS";
                _btnProfileGuide.Text = "Guide";
                _grpAuto.Text = "3. NCS Expert Strict-Locked Automation (Locked to CIC only)";
                _btnAutoRead.Text = "Auto Read CIC (Read-Only)";
                _btnAutoWrite.Text = "Auto Write CIC (4x Hard Lock)";
                _btnAbort.Text = "Abort (ESC)";
                _lblAutoNote.Text = "Uses Win32 handle messages only.\r\nVerifies CIC/Job/1-line MAN before write.\r\nAborts on any error popup.";
                _grpLog.Text = "4. Log";
            }
            UpdateRemoteBadge(_lastAnalysis);
        }

        private void InitReloadTimer()
        {
            _reloadTimer = new System.Windows.Forms.Timer();
            _reloadTimer.Interval = 400;
            _reloadTimer.Tick += delegate
            {
                _reloadTimer.Stop();
                if (!string.IsNullOrEmpty(_currentTrcPath) && File.Exists(_currentTrcPath))
                {
                    LoadAndAnalyzeTrc(_currentTrcPath, true);
                }
            };
        }

        private void TryStartWatcher()
        {
            try
            {
                if (_trcWatcher != null)
                {
                    _trcWatcher.EnableRaisingEvents = false;
                    _trcWatcher.Dispose();
                    _trcWatcher = null;
                }
                string workDir = GetWorkDir();
                if (!Directory.Exists(workDir))
                {
                    return;
                }
                _trcWatcher = new FileSystemWatcher(workDir, "FSW_PSW.TRC");
                _trcWatcher.NotifyFilter = NotifyFilters.LastWrite | NotifyFilters.Size | NotifyFilters.FileName;
                _trcWatcher.Changed += OnTrcFsChanged;
                _trcWatcher.Created += OnTrcFsChanged;
                _trcWatcher.Renamed += delegate(object s, RenamedEventArgs e)
                {
                    OnTrcFsChanged(s, e);
                };
                _trcWatcher.EnableRaisingEvents = true;
                AppendLog("已开始实时监听：" + Path.Combine(workDir, "FSW_PSW.TRC"));
            }
            catch (Exception ex)
            {
                AppendLog("启动目录监听失败：" + ex.Message);
            }
        }

        private void OnTrcFsChanged(object sender, FileSystemEventArgs e)
        {
            if (!IsHandleCreated || IsDisposed) return;
            try
            {
                BeginInvoke(new Action(delegate
                {
                    _currentTrcPath = e.FullPath;
                    _reloadTimer.Stop();
                    _reloadTimer.Start();
                }));
            }
            catch { }
        }

        private void RefreshEnvironment()
        {
            _ports = EnvManager.DetectSerialPorts();
            string prevPort = "";
            if (_cmbCom.SelectedItem is SerialPortInfo)
            {
                prevPort = ((SerialPortInfo)_cmbCom.SelectedItem).PortName;
            }
            _cmbCom.Items.Clear();
            int selectIdx = -1;
            for (int i = 0; i < _ports.Count; i++)
            {
                _cmbCom.Items.Add(_ports[i]);
                if (!string.IsNullOrEmpty(prevPort) && string.Equals(_ports[i].PortName, prevPort, StringComparison.OrdinalIgnoreCase))
                {
                    selectIdx = i;
                }
                else if (selectIdx < 0 && _ports[i].IsFtdi)
                {
                    selectIdx = i;
                }
            }
            if (_cmbCom.Items.Count > 0)
            {
                _cmbCom.SelectedIndex = selectIdx >= 0 ? selectIdx : 0;
            }

            NcsEnvReport rep = EnvManager.InspectNcsEnvironment(_txtNcs.Text.Trim(), _txtEdiabas.Text.Trim());

            string prevProf = _cmbProfile.SelectedItem != null ? _cmbProfile.SelectedItem.ToString() : "";
            _profiles = rep.Profiles;
            _cmbProfile.Items.Clear();
            int profIdx = -1;
            for (int i = 0; i < _profiles.Count; i++)
            {
                _cmbProfile.Items.Add(_profiles[i]);
                if (!string.IsNullOrEmpty(prevProf) && string.Equals(_profiles[i].ToString(), prevProf, StringComparison.OrdinalIgnoreCase))
                {
                    profIdx = i;
                }
            }
            if (_cmbProfile.Items.Count > 0)
            {
                _cmbProfile.SelectedIndex = profIdx >= 0 ? profIdx : 0;
            }

            bool isAdmin = EnvManager.IsAdministrator();
            _btnRestartAdmin.Enabled = !isAdmin;

            string status = string.Format(
                "权限: {0} | NCS: {1} | CIC字典: {2} 份{3} | OBD.INI: {4} | EDIABAS: {5} | FSW_PSW.MAN: {6}",
                isAdmin ? "管理员" : "普通用户",
                rep.NcsExeExists ? "已就绪" : "缺失",
                rep.CicDatenCount,
                string.IsNullOrEmpty(rep.CicDatenSample) ? "" : (" (" + rep.CicDatenSample + ")"),
                rep.ObdIniExists ? (rep.ObdIniPort + "/" + rep.ObdIniHardware) : "缺失",
                rep.EdiabasIniExists ? rep.EdiabasInterface : "缺失",
                rep.ManFileExists ? (rep.ManFileBytes == 0 ? "0B(干净)" : (rep.ManFileBytes + "B(注意清理!)")) : "未创建"
            );
            _lblEnvStatus.Text = status;
            AppendLog("环境体检完成：" + status);

            if (rep.ManFileExists && rep.ManFileBytes > 0)
            {
                AppendLog("提示：检测到 WORK\\FSW_PSW.MAN 非空（" + rep.ManFileBytes + " 字节）。写入其他 ECU 前务必先清零！");
            }
        }

        private void FixLatencyAndIni()
        {
            SerialPortInfo selected = _cmbCom.SelectedItem as SerialPortInfo;
            if (selected == null)
            {
                MessageBox.Show(this, "请先插入 K+DCAN 线并点击「刷新体检」，再选择对应 COM 口。", "提示", MessageBoxButtons.OK, MessageBoxIcon.Information);
                return;
            }

            if (selected.IsFtdi || !string.IsNullOrEmpty(selected.DeviceRegPath))
            {
                LatencyResult lr = EnvManager.SetFtdiLatencyTo1Ms(selected.DeviceRegPath);
                AppendLog(lr.Message);
                if (!lr.Ok && lr.NeedAdmin)
                {
                    DialogResult dr = MessageBox.Show(this,
                        lr.Message + "\r\n是否立即尝试以管理员身份重启本程序？",
                        "需要管理员权限", MessageBoxButtons.YesNo, MessageBoxIcon.Question);
                    if (dr == DialogResult.Yes)
                    {
                        RestartAsAdmin();
                        return;
                    }
                }
            }
            else
            {
                AppendLog("提示：所选串口不是 FTDI 设备，跳过 LatencyTimer 注册表修改。");
            }

            IniSyncResult ir = EnvManager.CheckAndSyncIni(_txtEdiabas.Text.Trim(), selected.PortName);
            AppendLog(ir.Message);
            MessageBox.Show(this, ir.Message, ir.Ok ? "配置同步完成" : "配置同步失败",
                MessageBoxButtons.OK, ir.Ok ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
            RefreshEnvironment();
        }

        private void RestartAsAdmin()
        {
            try
            {
                ProcessStartInfo psi = new ProcessStartInfo(Application.ExecutablePath);
                psi.Verb = "runas";
                Process.Start(psi);
                Close();
            }
            catch (Exception ex)
            {
                AppendLog("管理员提权重启已取消或失败：" + ex.Message);
            }
        }

        private void TryLoadDefaultTrc()
        {
            string p = Path.Combine(GetWorkDir(), "FSW_PSW.TRC");
            if (File.Exists(p))
            {
                LoadAndAnalyzeTrc(p, true);
            }
            else
            {
                UpdateRemoteBadge(null);
                _lblCicValidation.Text = "等待读取 WORK\\FSW_PSW.TRC（可在 NCS Expert 读取 CIC，或点击「手动加载 .TRC」）。";
            }
        }

        private void ManualLoadTrc()
        {
            OpenFileDialog dlg = new OpenFileDialog();
            dlg.Filter = "NCS Trace (*.TRC)|*.TRC|All Files (*.*)|*.*";
            string work = GetWorkDir();
            if (Directory.Exists(work))
            {
                dlg.InitialDirectory = work;
            }
            if (dlg.ShowDialog(this) == DialogResult.OK)
            {
                LoadAndAnalyzeTrc(dlg.FileName, false);
            }
        }

        private void LoadAndAnalyzeTrc(string path, bool silentIfSame)
        {
            _currentTrcPath = path;
            TraceAnalysisResult analysis = TracePatcher.AnalyzeFile(path);
            _lastAnalysis = analysis;
            UpdateRemoteBadge(analysis);

            _lblCicValidation.Text = analysis.ValidationMessage;
            _lblCicValidation.ForeColor = analysis.Ok ? Color.FromArgb(0, 110, 40) : Color.FromArgb(180, 0, 0);
            _txtDiff.Text = TracePatcher.BuildDiffPreview(path, "aktiv");

            if (!silentIfSame || !analysis.Ok)
            {
                AppendLog("加载 TRC [" + path + "]：" + analysis.ValidationMessage);
            }
        }

        private void UpdateRemoteBadge(TraceAnalysisResult analysis)
        {
            if (analysis == null || !analysis.HasRemoteHmi)
            {
                _lblRemoteBadge.Text = "REMOTE_HMI: 未知 / 未加载";
                _lblRemoteBadge.BackColor = Color.Gainsboro;
                _lblRemoteBadge.ForeColor = Color.DimGray;
                return;
            }

            string val = analysis.CurrentValue.ToLowerInvariant();
            _lblRemoteBadge.Text = "REMOTE_HMI = " + analysis.CurrentValue;
            if (val == "aktiv")
            {
                _lblRemoteBadge.BackColor = Color.FromArgb(204, 242, 208);
                _lblRemoteBadge.ForeColor = Color.FromArgb(0, 100, 20);
            }
            else if (val == "nicht_aktiv")
            {
                _lblRemoteBadge.BackColor = Color.FromArgb(255, 224, 178);
                _lblRemoteBadge.ForeColor = Color.FromArgb(150, 70, 0);
            }
            else
            {
                _lblRemoteBadge.BackColor = Color.FromArgb(255, 245, 175);
                _lblRemoteBadge.ForeColor = Color.FromArgb(120, 90, 0);
            }
        }

        private void GenerateManAktiv()
        {
            if (string.IsNullOrEmpty(_currentTrcPath) || !File.Exists(_currentTrcPath))
            {
                ManualLoadTrc();
                if (string.IsNullOrEmpty(_currentTrcPath) || !File.Exists(_currentTrcPath))
                {
                    return;
                }
            }

            string workDir = GetWorkDir();
            string manPath = Path.Combine(workDir, "FSW_PSW.MAN");
            string backupDir = Path.Combine(workDir, "backups");
            PatchResult pr = TracePatcher.PatchFileToMan(_currentTrcPath, manPath, backupDir, "aktiv", true);
            AppendLog(pr.Message);
            if (!string.IsNullOrEmpty(pr.BackupTrcPath))
            {
                _lastBackupTrcPath = pr.BackupTrcPath;
                AppendLog("已自动备份原车 TRC：" + pr.BackupTrcPath);
            }
            _txtDiff.Text = pr.DiffPreview;

            if (pr.Ok)
            {
                MessageBox.Show(this,
                    pr.Message + (string.IsNullOrEmpty(pr.BackupTrcPath) ? "" : ("\r\n\r\n原车备份：\r\n" + pr.BackupTrcPath)),
                    pr.AlreadyAtTarget ? "已处于激活状态" : "已生成 FSW_PSW.MAN",
                    MessageBoxButtons.OK, MessageBoxIcon.Information);
            }
            else
            {
                MessageBox.Show(this, pr.Message, "已拒绝生成 FSW_PSW.MAN", MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
            RefreshEnvironment();
        }

        private void ClearManNow()
        {
            try
            {
                string workDir = GetWorkDir();
                string msg = TracePatcher.ClearManFile(workDir, Path.Combine(workDir, "backups"));
                AppendLog(msg);
                MessageBox.Show(this, msg, "FSW_PSW.MAN 已清零", MessageBoxButtons.OK, MessageBoxIcon.Information);
                RefreshEnvironment();
            }
            catch (Exception ex)
            {
                AppendLog("清零 FSW_PSW.MAN 失败：" + ex.Message);
                MessageBox.Show(this, ex.Message, "清零失败", MessageBoxButtons.OK, MessageBoxIcon.Error);
            }
        }

        private void RestoreBackupNow()
        {
            OpenFileDialog dlg = new OpenFileDialog();
            dlg.Filter = "Backup TRC (*.TRC)|*.TRC|All Files (*.*)|*.*";
            string bakDir = Path.Combine(GetWorkDir(), "backups");
            if (Directory.Exists(bakDir))
            {
                dlg.InitialDirectory = bakDir;
            }
            if (!string.IsNullOrEmpty(_lastBackupTrcPath) && File.Exists(_lastBackupTrcPath))
            {
                dlg.FileName = _lastBackupTrcPath;
            }
            if (dlg.ShowDialog(this) != DialogResult.OK)
            {
                return;
            }

            string err;
            PatchResult pr = TracePatcher.RestoreBackupToMan(dlg.FileName, GetWorkDir(), out err);
            AppendLog(pr.Message);
            MessageBox.Show(this, pr.Message, pr.Ok ? "已恢复原车备份" : "恢复失败",
                MessageBoxButtons.OK, pr.Ok ? MessageBoxIcon.Information : MessageBoxIcon.Error);
            RefreshEnvironment();
        }

        private void OpenNcsExpert()
        {
            string exe = Path.Combine(_txtNcs.Text.Trim(), @"BIN\NCSEXPER.EXE");
            if (!File.Exists(exe)) exe = Path.Combine(_txtNcs.Text.Trim(), "NCSEXPER.EXE");
            if (!File.Exists(exe))
            {
                MessageBox.Show(this, "找不到 NCSEXPER.EXE，请先安装 BMW Standard Tools。", "提示", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }
            try
            {
                ProcessStartInfo psi = new ProcessStartInfo(exe);
                psi.WorkingDirectory = Path.GetDirectoryName(exe);
                Process.Start(psi);
                AppendLog("已启动 NCS Expert：" + exe);
            }
            catch (Exception ex)
            {
                AppendLog("启动 NCS Expert 失败：" + ex.Message);
            }
        }

        private void ShowProfileGuide()
        {
            string guide =
                "NCS Expert Profile 安全配置指引（一次性设置）：\r\n\r\n" +
                "1. 打开 NCS Expert -> File -> Load Profile -> 选择常用 Coding/Manipulation Profile。\r\n" +
                "2. 如不确定是否启用了 FSW_PSW.MAN 写入：\r\n" +
                "   - File -> Edit Profile（老版本常用密码：repxet）\r\n" +
                "   - 点击 FSW/PSW 按钮，勾选：\r\n" +
                "     [x] FSW-/PSW-Trace\r\n" +
                "     [x] FSW-/PSW-Manipulate with FSW_PSW.MAN\r\n" +
                "   - 确认并返回主界面（建议 Save Profile as... 另存为独立名字如 MANIP_CIC.PFL）。\r\n\r\n" +
                "3. 写入顺序：\r\n" +
                "   - 先在 NCS 读取 CIC（CODIERDATEN_LESEN）\r\n" +
                "   - 回到本工具点击「① 生成 FSW_PSW.MAN (仅改1行)」核对 Diff\r\n" +
                "   - 执行写入 CIC（SG_CODIEREN）\r\n" +
                "   - 写完立刻点击「② 写完清零 .MAN (防污染)」，长按音量键 25 秒重启 CIC！\r\n\r\n" +
                "切勿使用 Factory / Default / Werkseinstellung 等出厂恢复 Profile 写入！";
            MessageBox.Show(this, guide, "NCS Expert Profile 设置指引", MessageBoxButtons.OK, MessageBoxIcon.Information);
        }

        private void OnProfileSelectionChanged()
        {
            ProfileInfo pi = _cmbProfile.SelectedItem as ProfileInfo;
            if (pi != null && pi.IsRiskyReadOnlyOrFactory)
            {
                AppendLog("警告：" + pi.FileName + " — " + pi.Warning);
                _chkProfileConfirmed.Checked = false;
            }
        }

        private string SelectedChassisCode()
        {
            string s = _cmbChassis.SelectedItem == null ? "E89" : _cmbChassis.SelectedItem.ToString();
            int sp = s.IndexOf(' ');
            return sp > 0 ? s.Substring(0, sp) : s;
        }

        private string SelectedProfileName()
        {
            ProfileInfo pi = _cmbProfile.SelectedItem as ProfileInfo;
            return pi == null ? "" : pi.FileName;
        }

        private string GetWorkDir()
        {
            return Path.Combine(_txtNcs.Text.Trim(), "WORK");
        }

        private void StartAutoRead()
        {
            if (_busy) return;
            NcsAutomationOptions opt = BuildAutoOptions();
            SetBusy(true);
            AppendLog("开始执行 NCS Expert 自动读取 CIC（100% 只读 CODIERDATEN_LESEN）...");
            _automator.RunAutoReadCicAsync(opt).ContinueWith(delegate(System.Threading.Tasks.Task<NcsAutomationResult> t)
            {
                if (!IsHandleCreated || IsDisposed) return;
                BeginInvoke(new Action(delegate
                {
                    SetBusy(false);
                    if (t.IsFaulted)
                    {
                        AppendLog("自动读取异常：" + (t.Exception == null ? "未知" : t.Exception.GetBaseException().Message));
                        return;
                    }
                    NcsAutomationResult r = t.Result;
                    AppendLog((r.Ok ? "[成功] " : "[已停止] ") + r.Message);
                    if (r.Ok)
                    {
                        string trc = Path.Combine(GetWorkDir(), "FSW_PSW.TRC");
                        if (File.Exists(trc))
                        {
                            LoadAndAnalyzeTrc(trc, false);
                        }
                    }
                    MessageBox.Show(this, r.Message, r.Ok ? "自动读取完成" : "自动读取已停止",
                        MessageBoxButtons.OK, r.Ok ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
                }));
            });
        }

        private void StartAutoWrite()
        {
            if (_busy) return;
            if (!_chkProfileConfirmed.Checked)
            {
                MessageBox.Show(this,
                    "请先确认并勾选：\r\n「我已确认所选 Profile 已勾选 FSW_PSW.MAN 写入（非出厂恢复/只读 Profile）」",
                    "安全拦截", MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return;
            }

            string prof = SelectedProfileName();
            if (NcsAutomator.IsRiskyProfileName(prof))
            {
                MessageBox.Show(this,
                    "所选 Profile (" + prof + ") 疑似出厂恢复/只读 Profile，已被硬锁拒绝！\r\n请切换到已启用 FSW_PSW.MAN 写入的自定义 Profile。",
                    "安全硬锁拦截", MessageBoxButtons.OK, MessageBoxIcon.Error);
                return;
            }

            string workDir = GetWorkDir();
            string trcPath = Path.Combine(workDir, "FSW_PSW.TRC");
            string manPath = Path.Combine(workDir, "FSW_PSW.MAN");
            string manErr;
            if (!TracePatcher.VerifyManMatchesSingleRemoteHmiChange(trcPath, manPath, "aktiv", out manErr))
            {
                MessageBox.Show(this,
                    "写入前 MAN 单行校验未通过，已拒绝操作：\r\n" + manErr + "\r\n\r\n请先点击「① 生成 FSW_PSW.MAN (仅改1行)」。",
                    "安全硬锁拦截", MessageBoxButtons.OK, MessageBoxIcon.Error);
                return;
            }

            string confirmText =
                "即将通过 NCS Expert 强校验自动驾驶执行写入（请再次核对）：\r\n\r\n" +
                "  目标模块：CIC（锁死唯一允许）\r\n" +
                "  执行任务：SG_CODIEREN\r\n" +
                "  变更内容：仅修改 1 行 — REMOTE_HMI -> aktiv\r\n" +
                "  使用Profile：" + (string.IsNullOrEmpty(prof) ? "(当前 NCS 已加载)" : prof) + "\r\n" +
                "  原车备份：" + (string.IsNullOrEmpty(_lastBackupTrcPath) ? "请在 backups\\ 目录确认" : _lastBackupTrcPath) + "\r\n\r\n" +
                "请确保车辆处于点火 ON 状态、电瓶电压稳定、K+DCAN 线连接牢固。\r\n是否继续？";
            if (MessageBox.Show(this, confirmText, "写入 CIC 二次安全确认",
                MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2) != DialogResult.Yes)
            {
                AppendLog("用户取消自动写入。");
                return;
            }

            NcsAutomationOptions opt = BuildAutoOptions();
            SetBusy(true);
            AppendLog("开始执行 NCS Expert 四重硬锁自动写入 CIC (SG_CODIEREN)...");
            _automator.RunAutoWriteCicAsync(opt).ContinueWith(delegate(System.Threading.Tasks.Task<NcsAutomationResult> t)
            {
                if (!IsHandleCreated || IsDisposed) return;
                BeginInvoke(new Action(delegate
                {
                    SetBusy(false);
                    if (t.IsFaulted)
                    {
                        AppendLog("自动写入异常：" + (t.Exception == null ? "未知" : t.Exception.GetBaseException().Message));
                        return;
                    }
                    NcsAutomationResult r = t.Result;
                    AppendLog((r.Ok ? "[成功] " : "[已停止] ") + r.Message);
                    MessageBox.Show(this, r.Message, r.Ok ? "自动写入完成" : "自动写入已拦截/停止",
                        MessageBoxButtons.OK, r.Ok ? MessageBoxIcon.Information : MessageBoxIcon.Warning);
                    RefreshEnvironment();
                }));
            });
        }

        private NcsAutomationOptions BuildAutoOptions()
        {
            NcsAutomationOptions opt = new NcsAutomationOptions();
            opt.Chassis = SelectedChassisCode();
            opt.FaSourceEcu = _cmbFa.SelectedItem == null ? "CAS" : _cmbFa.SelectedItem.ToString();
            string exe = Path.Combine(_txtNcs.Text.Trim(), @"BIN\NCSEXPER.EXE");
            if (!File.Exists(exe)) exe = Path.Combine(_txtNcs.Text.Trim(), "NCSEXPER.EXE");
            opt.NcsExePath = exe;
            opt.WorkDir = GetWorkDir();
            opt.ProfileName = SelectedProfileName();
            return opt;
        }

        private void SetBusy(bool busy)
        {
            _busy = busy;
            _btnAutoRead.Enabled = !busy;
            _btnAutoWrite.Enabled = !busy;
            _btnAbort.Enabled = busy;
            _btnGenMan.Enabled = !busy;
            _btnClearMan.Enabled = !busy;
            _btnRestoreBak.Enabled = !busy;
        }

        private void AppendLog(string msg)
        {
            if (!IsHandleCreated || IsDisposed) return;
            if (InvokeRequired)
            {
                try
                {
                    BeginInvoke(new Action<string>(AppendLog), new object[] { msg });
                }
                catch { }
                return;
            }
            string line = "[" + DateTime.Now.ToString("HH:mm:ss") + "] " + msg + "\r\n";
            _txtLog.AppendText(line);
        }

        protected override void OnFormClosing(FormClosingEventArgs e)
        {
            _automator.RequestAbort();
            if (_trcWatcher != null)
            {
                _trcWatcher.EnableRaisingEvents = false;
                _trcWatcher.Dispose();
                _trcWatcher = null;
            }
            if (_reloadTimer != null)
            {
                _reloadTimer.Stop();
                _reloadTimer.Dispose();
                _reloadTimer = null;
            }
            base.OnFormClosing(e);
        }
    }
}
