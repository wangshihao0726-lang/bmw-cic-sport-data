using System;
using System.Collections.Generic;
using System.IO;
using System.Text;

namespace BmwCicRemoteHmiHelper
{
    public sealed class TraceAnalysisResult
    {
        public bool Ok;
        public bool HasRemoteHmi;
        public bool IsConfirmedCic;
        public bool IsSuspiciousOtherModule;
        public int CicFingerprintHits;
        public string MatchedFingerprints;
        public string SuspiciousFingerprints;
        public string CurrentValue;
        public int KeyLineIndex;
        public int ValueLineIndex;
        public string ValueIndent;
        public string NewLine;
        public int TotalLines;
        public string ValidationMessage;

        public TraceAnalysisResult()
        {
            MatchedFingerprints = "";
            SuspiciousFingerprints = "";
            CurrentValue = "";
            ValueIndent = "\t";
            NewLine = "\r\n";
            KeyLineIndex = -1;
            ValueLineIndex = -1;
            ValidationMessage = "";
        }
    }

    public sealed class PatchResult
    {
        public bool Ok;
        public bool AlreadyAtTarget;
        public string Message;
        public string BackupTrcPath;
        public string ManFilePath;
        public string DiffPreview;
        public string OldValue;
        public string NewValue;
        public int ChangedLineNumber;

        public PatchResult()
        {
            Message = "";
            BackupTrcPath = "";
            ManFilePath = "";
            DiffPreview = "";
            OldValue = "";
            NewValue = "";
        }
    }

    public static class TracePatcher
    {
        // Windows-1252 preserves every byte 0x00..0xFF cleanly for German umlauts
        // found in BMW NCS Expert trace files.
        public static readonly Encoding TraceEncoding = Encoding.GetEncoding(1252);

        private static readonly string[] CicExactKeys = new string[]
        {
            "TEXTKUERZUNG",
            "ALTERNATIV_ROUTEN",
            "LEGAL_DISCLAIMER_TIME",
            "SPEEDLOCK_X_KMH_MAX",
            "VIDEO_NUR_MIT_HANDBREMSE",
            "NAVI_VARIANTE",
            "AUDIO_SYSTEM_CIC",
            "CIC_HIGH",
            "HUD_ROTATION",
            "SL06_IBA_1"
        };

        private static readonly string[] CicPrefixes = new string[]
        {
            "CDMM_",
            "MACRO_",
            "HUD_",
            "ENT_",
            "NAVI_"
        };

        private static readonly string[] OtherModuleKeys = new string[]
        {
            // CAS
            "KOMFORTSCHLIESSUNG_FB",
            "FH_KOMFORTSCHLIESSUNG",
            "ER_KEYOUT_AUTOVR",
            "ANLAESSERSPERRE_KLR",
            // FRM / NFRM
            "PWM_RL_BL_1_FKT_SL",
            "ASP_BEIKLAPPEN_BEI_KOMFORTSCHL",
            "BFD_1_ALGORITHMUS",
            "WELCOMELIGHT_ENABLE",
            "WL_FUNKTION_NSW",
            // KOMBI
            "BC_DIGITAL_V",
            "BC_DIGITAL_V_KORREKTUR",
            "TACHO_SKALENENDWERT",
            "CC_MELD_TANK_DECKEL",
            // DME / DDE
            "SOLL_LEERLAUFDREHZAHL",
            "MSA_TASTER_MEM",
            "KRAFTSTOFFPUMPE_VERBAUT"
        };

        public static string[] SplitLinesPreserve(string content, out string newLine)
        {
            if (content == null)
            {
                newLine = "\r\n";
                return new string[0];
            }

            if (content.IndexOf("\r\n", StringComparison.Ordinal) >= 0)
            {
                newLine = "\r\n";
            }
            else if (content.IndexOf('\n') >= 0)
            {
                newLine = "\n";
            }
            else
            {
                newLine = "\r\n";
            }

            string normalized = content.Replace("\r\n", "\n");
            if (normalized.Length == 0)
            {
                return new string[0];
            }
            return normalized.Split('\n');
        }

        private static bool IsKeyLine(string line)
        {
            if (string.IsNullOrEmpty(line))
            {
                return false;
            }
            char c = line[0];
            if (c == ' ' || c == '\t' || c == '/' || c == '#' || c == ';' || c == '*' || c == '\r' || c == '\n')
            {
                return false;
            }
            return true;
        }

        private static bool IsIndentedValueLine(string line)
        {
            if (string.IsNullOrEmpty(line))
            {
                return false;
            }
            if (line[0] != '\t' && line[0] != ' ')
            {
                return false;
            }
            return line.Trim().Length > 0;
        }

        private static string ExtractLeadingWhitespace(string line)
        {
            int i = 0;
            while (i < line.Length && (line[i] == '\t' || line[i] == ' '))
            {
                i++;
            }
            return i > 0 ? line.Substring(0, i) : "\t";
        }

        public static TraceAnalysisResult AnalyzeText(string content)
        {
            TraceAnalysisResult res = new TraceAnalysisResult();
            if (string.IsNullOrEmpty(content))
            {
                res.Ok = false;
                res.ValidationMessage = "FSW_PSW.TRC 文件为空或无法读取。";
                return res;
            }

            string newLine;
            string[] lines = SplitLinesPreserve(content, out newLine);
            res.NewLine = newLine;
            res.TotalLines = lines.Length;

            if (lines.Length == 0)
            {
                res.Ok = false;
                res.ValidationMessage = "FSW_PSW.TRC 没有有效内容。";
                return res;
            }

            int remoteHmiKeyCount = 0;
            int validKeyCount = 0;
            HashSet<string> cicHits = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            HashSet<string> otherHits = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            for (int i = 0; i < lines.Length; i++)
            {
                string raw = lines[i];
                if (!IsKeyLine(raw))
                {
                    continue;
                }

                string key = raw.Trim();
                if (key.Length == 0)
                {
                    continue;
                }
                validKeyCount++;

                if (string.Equals(key, "REMOTE_HMI", StringComparison.OrdinalIgnoreCase))
                {
                    remoteHmiKeyCount++;
                    if (remoteHmiKeyCount == 1)
                    {
                        res.KeyLineIndex = i;
                        if (i + 1 < lines.Length && IsIndentedValueLine(lines[i + 1]))
                        {
                            res.ValueLineIndex = i + 1;
                            res.ValueIndent = ExtractLeadingWhitespace(lines[i + 1]);
                            res.CurrentValue = lines[i + 1].Trim();
                            res.HasRemoteHmi = true;
                        }
                    }
                }

                for (int k = 0; k < CicExactKeys.Length; k++)
                {
                    if (string.Equals(key, CicExactKeys[k], StringComparison.OrdinalIgnoreCase))
                    {
                        cicHits.Add(CicExactKeys[k]);
                    }
                }

                for (int p = 0; p < CicPrefixes.Length; p++)
                {
                    if (key.StartsWith(CicPrefixes[p], StringComparison.OrdinalIgnoreCase))
                    {
                        cicHits.Add(CicPrefixes[p] + "*");
                    }
                }

                for (int m = 0; m < OtherModuleKeys.Length; m++)
                {
                    if (string.Equals(key, OtherModuleKeys[m], StringComparison.OrdinalIgnoreCase))
                    {
                        otherHits.Add(OtherModuleKeys[m]);
                    }
                }
            }

            res.CicFingerprintHits = cicHits.Count;
            res.MatchedFingerprints = JoinSorted(cicHits);
            res.SuspiciousFingerprints = JoinSorted(otherHits);
            res.IsSuspiciousOtherModule = (otherHits.Count > 0 && cicHits.Count < 2);

            if (validKeyCount == 0)
            {
                res.Ok = false;
                res.ValidationMessage = "文件格式损坏：未检测到任何 NCS Expert 顶格参数键名。";
                return res;
            }

            if (remoteHmiKeyCount > 1)
            {
                res.Ok = false;
                res.ValidationMessage = "检测到多个 REMOTE_HMI 条目，文件可能损坏或被拼接，已拒绝修改。";
                return res;
            }

            if (!res.HasRemoteHmi)
            {
                res.Ok = false;
                res.IsConfirmedCic = false;
                if (otherHits.Count > 0)
                {
                    res.ValidationMessage = "拒绝操作：未找到 REMOTE_HMI，且检测到疑似其他模块特征（" + res.SuspiciousFingerprints + "），这可能不是 CIC 模块！";
                }
                else
                {
                    res.ValidationMessage = "拒绝操作：该 FSW_PSW.TRC 中不存在 REMOTE_HMI 参数，请确认 NCS Expert 读取的是 CIC 模块。";
                }
                return res;
            }

            if (res.IsSuspiciousOtherModule)
            {
                res.Ok = false;
                res.IsConfirmedCic = false;
                res.ValidationMessage = "拒绝操作：虽出现 REMOTE_HMI，但未命中足够 CIC 特征且检测到其他模块参数（" + res.SuspiciousFingerprints + "）。";
                return res;
            }

            if (res.CicFingerprintHits < 2)
            {
                res.Ok = false;
                res.IsConfirmedCic = false;
                res.ValidationMessage = "拒绝操作：仅命中 " + res.CicFingerprintHits + " 个 CIC 特征指纹（要求 >= 2 个），无法确认该文件来自 CIC 模块。";
                return res;
            }

            res.IsConfirmedCic = true;
            res.Ok = true;
            res.ValidationMessage = "CIC 特征校验通过（命中 " + res.CicFingerprintHits + " 项：" + res.MatchedFingerprints + "），当前 REMOTE_HMI = " + res.CurrentValue;
            return res;
        }

        public static TraceAnalysisResult AnalyzeFile(string trcPath)
        {
            if (string.IsNullOrEmpty(trcPath) || !File.Exists(trcPath))
            {
                TraceAnalysisResult missing = new TraceAnalysisResult();
                missing.Ok = false;
                missing.ValidationMessage = "找不到 FSW_PSW.TRC 文件：" + (trcPath ?? "");
                return missing;
            }

            try
            {
                FileInfo fi = new FileInfo(trcPath);
                if (fi.Length == 0)
                {
                    TraceAnalysisResult empty = new TraceAnalysisResult();
                    empty.Ok = false;
                    empty.ValidationMessage = "FSW_PSW.TRC 为空文件（0 字节），请先在 NCS Expert 读取 CIC。";
                    return empty;
                }
                string text = File.ReadAllText(trcPath, TraceEncoding);
                return AnalyzeText(text);
            }
            catch (Exception ex)
            {
                TraceAnalysisResult err = new TraceAnalysisResult();
                err.Ok = false;
                err.ValidationMessage = "读取 FSW_PSW.TRC 失败：" + ex.Message;
                return err;
            }
        }

        public static string BuildDiffPreview(string trcPath, string targetValue)
        {
            if (string.IsNullOrEmpty(targetValue))
            {
                targetValue = "aktiv";
            }

            TraceAnalysisResult analysis = AnalyzeFile(trcPath);
            if (!analysis.Ok)
            {
                return "[校验未通过] " + analysis.ValidationMessage;
            }

            string text = File.ReadAllText(trcPath, TraceEncoding);
            string newLine;
            string[] lines = SplitLinesPreserve(text, out newLine);

            int lineNo = analysis.ValueLineIndex + 1;
            string oldLine = lines[analysis.ValueLineIndex];
            string newLineText = analysis.ValueIndent + targetValue.Trim();

            StringBuilder sb = new StringBuilder();
            sb.AppendLine("目标文件: FSW_PSW.MAN (共 " + lines.Length + " 行)");
            if (string.Equals(analysis.CurrentValue, targetValue.Trim(), StringComparison.OrdinalIgnoreCase))
            {
                sb.AppendLine("状态: REMOTE_HMI 已经是 " + analysis.CurrentValue + "，无需修改（差异行数: 0）。");
                return sb.ToString();
            }

            sb.AppendLine("严格单行变更校验（差异行数: 1，其余 " + (lines.Length - 1) + " 行逐字节不变）:");
            sb.AppendLine("  " + (analysis.KeyLineIndex + 1) + ": " + lines[analysis.KeyLineIndex]);
            sb.AppendLine("- " + lineNo + ": " + oldLine);
            sb.AppendLine("+ " + lineNo + ": " + newLineText);
            return sb.ToString();
        }

        public static string CreateTimestampedBackup(string sourcePath, string backupDir, string prefix)
        {
            if (!File.Exists(sourcePath))
            {
                throw new FileNotFoundException("待备份文件不存在", sourcePath);
            }
            if (!Directory.Exists(backupDir))
            {
                Directory.CreateDirectory(backupDir);
            }

            string stamp = DateTime.Now.ToString("yyyyMMdd_HHmmss");
            string safePrefix = string.IsNullOrEmpty(prefix) ? "FSW_PSW_CIC" : prefix;
            string candidate = Path.Combine(backupDir, safePrefix + "_" + stamp + ".TRC");
            int seq = 1;
            while (File.Exists(candidate))
            {
                candidate = Path.Combine(backupDir, safePrefix + "_" + stamp + "_" + seq + ".TRC");
                seq++;
            }

            File.Copy(sourcePath, candidate, false);
            return candidate;
        }

        public static PatchResult PatchFileToMan(string trcPath, string manPath, string backupDir, string targetValue, bool createBackup)
        {
            PatchResult result = new PatchResult();
            if (string.IsNullOrEmpty(targetValue))
            {
                targetValue = "aktiv";
            }
            targetValue = targetValue.Trim();

            if (!string.Equals(targetValue, "aktiv", StringComparison.OrdinalIgnoreCase) &&
                !string.Equals(targetValue, "nicht_aktiv", StringComparison.OrdinalIgnoreCase) &&
                !string.Equals(targetValue, "restricted", StringComparison.OrdinalIgnoreCase))
            {
                result.Ok = false;
                result.Message = "不支持的目标值：" + targetValue + "（仅允许 aktiv / nicht_aktiv / restricted）。";
                return result;
            }

            TraceAnalysisResult analysis = AnalyzeFile(trcPath);
            if (!analysis.Ok)
            {
                result.Ok = false;
                result.Message = analysis.ValidationMessage;
                return result;
            }

            try
            {
                string originalContent = File.ReadAllText(trcPath, TraceEncoding);
                string newLine;
                string[] trcLines = SplitLinesPreserve(originalContent, out newLine);
                string[] manLines = (string[])trcLines.Clone();

                result.OldValue = analysis.CurrentValue;
                result.NewValue = targetValue;
                result.ChangedLineNumber = analysis.ValueLineIndex + 1;
                result.ManFilePath = manPath;

                bool alreadyAtTarget = string.Equals(analysis.CurrentValue, targetValue, StringComparison.OrdinalIgnoreCase);
                if (alreadyAtTarget)
                {
                    result.AlreadyAtTarget = true;
                    result.Ok = true;
                    result.DiffPreview = BuildDiffPreview(trcPath, targetValue);
                    result.Message = "REMOTE_HMI 已经是 " + analysis.CurrentValue + "，无需生成修改后的 FSW_PSW.MAN。";
                    return result;
                }

                manLines[analysis.ValueLineIndex] = analysis.ValueIndent + targetValue;

                // Hard assertion: exact same line count and strictly 1 differing line at REMOTE_HMI value index.
                int diffCount = 0;
                int diffIdx = -1;
                if (trcLines.Length != manLines.Length)
                {
                    throw new InvalidOperationException("内部断言失败：生成前后行数不一致！");
                }
                for (int i = 0; i < trcLines.Length; i++)
                {
                    if (!string.Equals(trcLines[i], manLines[i], StringComparison.Ordinal))
                    {
                        diffCount++;
                        diffIdx = i;
                    }
                }
                if (diffCount != 1 || diffIdx != analysis.ValueLineIndex)
                {
                    throw new InvalidOperationException(
                        "内部断言失败：期望仅修改第 " + (analysis.ValueLineIndex + 1) +
                        " 行，实际差异行数=" + diffCount + "，位置=" + (diffIdx + 1) + "。已拒绝写入！");
                }

                if (createBackup && !string.IsNullOrEmpty(backupDir))
                {
                    result.BackupTrcPath = CreateTimestampedBackup(trcPath, backupDir, "FSW_PSW_CIC");
                }

                string manDir = Path.GetDirectoryName(manPath);
                if (!string.IsNullOrEmpty(manDir) && !Directory.Exists(manDir))
                {
                    Directory.CreateDirectory(manDir);
                }

                string output = string.Join(newLine, manLines);
                string tmpPath = manPath + ".tmp";
                File.WriteAllText(tmpPath, output, TraceEncoding);

                // Re-verify written bytes on disk against source TRC before atomic replace.
                string verifyErr;
                if (!VerifyManMatchesSingleRemoteHmiChange(trcPath, tmpPath, targetValue, out verifyErr))
                {
                    try { File.Delete(tmpPath); } catch { }
                    throw new InvalidOperationException("落盘复核失败：" + verifyErr);
                }

                if (File.Exists(manPath))
                {
                    File.Delete(manPath);
                }
                File.Move(tmpPath, manPath);

                result.Ok = true;
                result.DiffPreview = BuildDiffPreview(trcPath, targetValue);
                result.Message = "已安全生成 FSW_PSW.MAN（严格单行变更：第 " + result.ChangedLineNumber +
                    " 行 REMOTE_HMI " + result.OldValue + " -> " + result.NewValue + "）。";
                return result;
            }
            catch (Exception ex)
            {
                result.Ok = false;
                result.Message = "生成 FSW_PSW.MAN 失败：" + ex.Message;
                return result;
            }
        }

        public static bool VerifyManMatchesSingleRemoteHmiChange(string trcPath, string manPath, string expectedValue, out string error)
        {
            error = "";
            if (string.IsNullOrEmpty(expectedValue))
            {
                expectedValue = "aktiv";
            }

            if (!File.Exists(trcPath))
            {
                error = "缺失 FSW_PSW.TRC：" + trcPath;
                return false;
            }
            if (!File.Exists(manPath))
            {
                error = "缺失 FSW_PSW.MAN：" + manPath;
                return false;
            }

            FileInfo manInfo = new FileInfo(manPath);
            if (manInfo.Length == 0)
            {
                error = "FSW_PSW.MAN 为 0 字节，尚未生成激活文件。";
                return false;
            }

            TraceAnalysisResult trcAnalysis = AnalyzeFile(trcPath);
            if (!trcAnalysis.Ok)
            {
                error = "FSW_PSW.TRC 校验失败：" + trcAnalysis.ValidationMessage;
                return false;
            }

            string trcText = File.ReadAllText(trcPath, TraceEncoding);
            string manText = File.ReadAllText(manPath, TraceEncoding);
            string trcNl;
            string manNl;
            string[] trcLines = SplitLinesPreserve(trcText, out trcNl);
            string[] manLines = SplitLinesPreserve(manText, out manNl);

            if (trcLines.Length != manLines.Length)
            {
                error = "FSW_PSW.MAN 行数 (" + manLines.Length + ") 与 FSW_PSW.TRC (" + trcLines.Length + ") 不一致。";
                return false;
            }

            if (!string.Equals(trcNl, manNl, StringComparison.Ordinal))
            {
                error = "FSW_PSW.MAN 换行符格式与原车 TRC 不一致。";
                return false;
            }

            int diffCount = 0;
            int diffIdx = -1;
            for (int i = 0; i < trcLines.Length; i++)
            {
                if (!string.Equals(trcLines[i], manLines[i], StringComparison.Ordinal))
                {
                    diffCount++;
                    diffIdx = i;
                }
            }

            if (diffCount == 0)
            {
                if (!string.Equals(trcAnalysis.CurrentValue, expectedValue.Trim(), StringComparison.OrdinalIgnoreCase))
                {
                    error = "FSW_PSW.MAN 与 FSW_PSW.TRC 完全相同，未将 REMOTE_HMI 改为 " + expectedValue + "。";
                    return false;
                }
                return true;
            }

            if (diffCount != 1)
            {
                error = "危险！FSW_PSW.MAN 与 FSW_PSW.TRC 存在 " + diffCount + " 处差异（严格限制只允许 1 处 REMOTE_HMI 改动）！";
                return false;
            }

            if (diffIdx != trcAnalysis.ValueLineIndex)
            {
                error = "危险！唯一差异不在 REMOTE_HMI 值行（期望行 " + (trcAnalysis.ValueLineIndex + 1) + "，实际行 " + (diffIdx + 1) + "）！";
                return false;
            }

            string actualVal = manLines[diffIdx].Trim();
            if (!string.Equals(actualVal, expectedValue.Trim(), StringComparison.OrdinalIgnoreCase))
            {
                error = "FSW_PSW.MAN 的 REMOTE_HMI 值 (" + actualVal + ") 不等于期望值 (" + expectedValue + ")。";
                return false;
            }

            return true;
        }

        public static string ClearManFile(string workDir, string backupDir)
        {
            if (string.IsNullOrEmpty(workDir))
            {
                throw new ArgumentException("workDir 不能为空");
            }
            if (!Directory.Exists(workDir))
            {
                Directory.CreateDirectory(workDir);
            }

            string manPath = Path.Combine(workDir, "FSW_PSW.MAN");
            string note = "";
            if (File.Exists(manPath))
            {
                FileInfo fi = new FileInfo(manPath);
                if (fi.Length > 0 && !string.IsNullOrEmpty(backupDir))
                {
                    if (!Directory.Exists(backupDir))
                    {
                        Directory.CreateDirectory(backupDir);
                    }
                    string bak = Path.Combine(backupDir, "FSW_PSW_CLEARED_" + DateTime.Now.ToString("yyyyMMdd_HHmmss") + ".MAN");
                    int seq = 1;
                    while (File.Exists(bak))
                    {
                        bak = Path.Combine(backupDir, "FSW_PSW_CLEARED_" + DateTime.Now.ToString("yyyyMMdd_HHmmss") + "_" + seq + ".MAN");
                        seq++;
                    }
                    File.Copy(manPath, bak, false);
                    note = "（清零前已备份至 " + bak + "）";
                }
            }

            File.WriteAllBytes(manPath, new byte[0]);
            return "已将 FSW_PSW.MAN 安全清零为 0 字节，避免污染其他 ECU 模块。" + note;
        }

        public static PatchResult RestoreBackupToMan(string backupTrcPath, string workDir, out string error)
        {
            error = "";
            PatchResult result = new PatchResult();
            if (string.IsNullOrEmpty(backupTrcPath) || !File.Exists(backupTrcPath))
            {
                error = "找不到指定的原车备份文件：" + (backupTrcPath ?? "");
                result.Ok = false;
                result.Message = error;
                return result;
            }

            TraceAnalysisResult analysis = AnalyzeFile(backupTrcPath);
            if (!analysis.Ok)
            {
                error = "备份文件未通过 CIC 安全校验：" + analysis.ValidationMessage;
                result.Ok = false;
                result.Message = error;
                return result;
            }

            string manPath = Path.Combine(workDir, "FSW_PSW.MAN");
            try
            {
                if (!Directory.Exists(workDir))
                {
                    Directory.CreateDirectory(workDir);
                }
                File.Copy(backupTrcPath, manPath, true);
                result.Ok = true;
                result.ManFilePath = manPath;
                result.BackupTrcPath = backupTrcPath;
                result.OldValue = analysis.CurrentValue;
                result.NewValue = analysis.CurrentValue;
                result.Message = "已将原车备份原样写入 FSW_PSW.MAN（REMOTE_HMI=" + analysis.CurrentValue + "），可在 NCS Expert 中执行 SG_CODIEREN 恢复。";
                return result;
            }
            catch (Exception ex)
            {
                error = "恢复原车备份失败：" + ex.Message;
                result.Ok = false;
                result.Message = error;
                return result;
            }
        }

        private static string JoinSorted(HashSet<string> items)
        {
            List<string> list = new List<string>(items);
            list.Sort(StringComparer.OrdinalIgnoreCase);
            return string.Join(", ", list.ToArray());
        }
    }
}
