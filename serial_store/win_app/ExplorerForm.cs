using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Drawing;
using System.IO;
using System.IO.Ports;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows.Forms;

namespace NorExplorer
{
    internal sealed class ExplorerForm : Form
    {
        private readonly ComboBox ports = new ComboBox { Width = 90, AccessibleName = "COM 포트" };
        private readonly ToolStripButton connect = new ToolStripButton("연결");
        private readonly ToolStripButton mount = new ToolStripButton("마운트");
        private readonly ToolStripButton format = new ToolStripButton("포맷");
        private readonly ToolStripButton refresh = new ToolStripButton("새로 고침");
        private readonly ToolStripButton upload = new ToolStripButton("업로드");
        private readonly ToolStripButton download = new ToolStripButton("다른 이름으로 저장");
        private readonly ToolStripStatusLabel status = new ToolStripStatusLabel();
        private readonly ToolStripProgressBar progress = new ToolStripProgressBar
        {
            Style = ProgressBarStyle.Marquee, MarqueeAnimationSpeed = 25, Visible = false
        };
        private readonly ListView device = CreateList();
        private NorClient client;
        private bool busy;
        private bool mounted;

        [STAThread]
        private static void Main()
        {
            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);
            Application.Run(new ExplorerForm());
        }

        public ExplorerForm()
        {
            Text = "NOR Flash 파일 탐색기";
            Font = SystemFonts.MessageBoxFont;
            AutoScaleMode = AutoScaleMode.Font;
            StartPosition = FormStartPosition.CenterScreen;
            ClientSize = new Size(720, 540);
            MinimumSize = new Size(610, 360);

            var toolbar = new ToolStrip { GripStyle = ToolStripGripStyle.Hidden, Padding = new Padding(8, 4, 8, 4) };
            toolbar.Items.AddRange(new ToolStripItem[]
            {
                new ToolStripLabel("COM 포트"), new ToolStripControlHost(ports), connect,
                new ToolStripSeparator(), mount, format, refresh,
                new ToolStripSeparator(), upload, download
            });
            var footer = new StatusStrip();
            footer.Items.AddRange(new ToolStripItem[] { status, progress });

            Controls.Add(device);
            Controls.Add(footer);
            Controls.Add(toolbar);

            ports.DropDown += (sender, e) => LoadPorts();
            connect.Click += async (sender, e) => await ToggleConnection();
            mount.Click += async (sender, e) => await ChangeMount(false);
            format.Click += async (sender, e) => await ChangeMount(true);
            refresh.Click += async (sender, e) => await RefreshDevice();
            upload.Click += async (sender, e) =>
            {
                using (var dialog = new OpenFileDialog { Multiselect = true, RestoreDirectory = true })
                    if (dialog.ShowDialog(this) == DialogResult.OK)
                        await UploadFiles(dialog.FileNames);
            };
            download.Click += async (sender, e) => await SaveSelected();
            device.ItemActivate += async (sender, e) => await PreviewSelected();
            device.SelectedIndexChanged += (sender, e) => UpdateControls();
            device.ItemDrag += (sender, e) =>
            {
                if (e.Button == MouseButtons.Left)
                    DragDeviceFiles();
            };
            device.DragEnter += DeviceDragOver;
            device.DragOver += DeviceDragOver;
            device.DragDrop += async (sender, e) =>
            {
                if (CanUpload(e.Data))
                    await UploadFiles((string[])e.Data.GetData(DataFormats.FileDrop));
            };
            FormClosing += (sender, e) => e.Cancel = busy;
            FormClosed += (sender, e) => Disconnect();

            LoadPorts();
            UpdateControls();
            status.Text = "장치의 Main data 포트를 선택하거나 입력하세요.";
        }

        private static ListView CreateList()
        {
            var list = new ListView
            {
                View = View.Details, Dock = DockStyle.Fill, FullRowSelect = true,
                HideSelection = false, AllowDrop = true, ShowItemToolTips = true, AccessibleName = "장치 파일"
            };
            list.Columns.Add("이름", 320);
            list.Columns.Add("크기 (바이트)", 120, HorizontalAlignment.Right);
            list.Columns.Add("CRC32", 100);
            return list;
        }

        private void LoadPorts()
        {
            string current = ports.Text;
            ports.Items.Clear();
            ports.Items.AddRange(SerialPort.GetPortNames().OrderBy(name => name).ToArray());
            ports.Text = current;
        }

        private static void FillList(ListView view, ListViewItem[] items)
        {
            view.BeginUpdate();
            view.Items.Clear();
            view.Items.AddRange(items);
            view.EndUpdate();
        }

        private void SetDeviceFiles(DeviceFile[] files)
        {
            FillList(device, files.OrderBy(file => file.Name).Select(file =>
                new ListViewItem(new[] { file.Name, file.Size.ToString("N0"), file.Crc.ToString("X8") })
                { Tag = file, ToolTipText = file.Name }).ToArray());
            UpdateControls();
        }

        private void UpdateControls()
        {
            bool connected = client != null;
            connect.Text = connected ? "연결 해제" : "연결";
            ports.Enabled = !busy && !connected;
            connect.Enabled = !busy;
            refresh.Enabled = mount.Enabled = format.Enabled = !busy && connected;
            upload.Enabled = !busy && mounted;
            download.Enabled = !busy && mounted && device.SelectedItems.Count == 1;
            progress.Visible = busy;
        }

        private async Task ToggleConnection()
        {
            if (client != null)
            {
                Disconnect();
                status.Text = "연결을 해제했습니다.";
                return;
            }
            string portName = ports.Text.Trim().ToUpperInvariant();
            if (!Regex.IsMatch(portName, @"\ACOM[1-9][0-9]*\z"))
            {
                ShowError("COM 포트를 입력하세요. 예를 들어 COM3을 입력할 수 있습니다.");
                return;
            }

            await Run("장치 연결 중…", async () =>
            {
                client = await Task.Run(() => new NorClient(portName));
                await ReadDeviceList();
            });
        }

        private void Disconnect()
        {
            NorClient previous = client;
            client = null;
            mounted = false;
            SetDeviceFiles(new DeviceFile[0]);
            if (previous != null)
                TryLocal(previous.Dispose);
        }

        private async Task RefreshDevice()
        {
            if (client != null)
                await Run("파일 목록 조회 중…", ReadDeviceList);
        }

        private async Task ReadDeviceList()
        {
            try
            {
                var files = await Task.Run(() => client.ListFiles());
                mounted = true;
                SetDeviceFiles(files);
                status.Text = string.Format("{0}  ·  파일 {1:N0}개", ports.Text, files.Length);
            }
            catch (DeviceException error) when (error.Status == 3)
            {
                mounted = false;
                SetDeviceFiles(new DeviceFile[0]);
                status.Text = ports.Text + "  ·  키를 입력해 마운트하세요.";
            }
        }

        private async Task ChangeMount(bool erase)
        {
            string title = erase ? "포맷" : "마운트";
            byte[] key = PromptKey(title, erase);
            if (key == null)
                return;
            try
            {
                if (erase && MessageBox.Show(this, "장치의 모든 파일과 기존 키를 지웁니다. 포맷하시겠습니까?",
                    title, MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2) != DialogResult.Yes)
                    return;
                await Run(title + " 중…", async () =>
                {
                    if (erase)
                    {
                        mounted = false;
                        SetDeviceFiles(new DeviceFile[0]);
                    }
                    await Task.Run(() =>
                    {
                        if (erase)
                            client.Format(key);
                        else
                            client.Mount(key);
                    });
                    await ReadDeviceList();
                });
            }
            finally
            {
                Array.Clear(key, 0, key.Length);
            }
        }

        private byte[] PromptKey(string title, bool erase)
        {
            using (var dialog = new Form
            {
                Text = title, ClientSize = new Size(350, 108), FormBorderStyle = FormBorderStyle.FixedDialog,
                StartPosition = FormStartPosition.CenterParent, MinimizeBox = false, MaximizeBox = false,
                ShowInTaskbar = false, Font = Font, AutoScaleMode = AutoScaleMode.Font
            })
            {
                var label = new Label { Left = 12, Top = 10, Width = 320, Text = erase ? "새 마운트 키" : "마운트 키" };
                var input = new TextBox { Left = 12, Top = 34, Width = 326, UseSystemPasswordChar = true, AccessibleName = label.Text };
                var ok = new Button { Left = 182, Top = 68, Text = "확인" };
                var cancel = new Button { Left = 263, Top = 68, Text = "취소", DialogResult = DialogResult.Cancel };
                byte[] key = null;
                ok.Click += (sender, e) =>
                {
                    try
                    {
                        key = NorClient.EncodeKey(input.Text);
                        dialog.DialogResult = DialogResult.OK;
                    }
                    catch (ArgumentException error)
                    {
                        MessageBox.Show(dialog, error.Message, title, MessageBoxButtons.OK, MessageBoxIcon.Warning);
                        input.Focus();
                    }
                };
                dialog.Controls.AddRange(new Control[] { label, input, ok, cancel });
                dialog.AcceptButton = ok;
                dialog.CancelButton = cancel;
                dialog.ActiveControl = input;
                return dialog.ShowDialog(this) == DialogResult.OK ? key : null;
            }
        }

        private async Task UploadFiles(string[] paths)
        {
            if (!mounted || busy)
                return;
            await Run("장치에 파일 업로드 중…", async () =>
            {
                int written = 0;
                try
                {
                    foreach (string path in paths)
                    {
                        status.Text = "업로드 중  ·  " + Path.GetFileName(path);
                        await Task.Run(() => client.Put(path));
                        written++;
                    }
                }
                catch (DeviceException) when (!client.TransferPending)
                {
                    await ReadDeviceList();
                    throw;
                }
                await ReadDeviceList();
                status.Text = string.Format("{0}개 파일을 업로드했습니다.", written);
            });
        }

        private DeviceFile[] SelectedFiles()
        {
            return device.SelectedItems.Cast<ListViewItem>().Select(item => (DeviceFile)item.Tag).ToArray();
        }

        private async Task SaveSelected()
        {
            var files = SelectedFiles();
            if (busy || files.Length != 1)
                return;
            using (var dialog = new SaveFileDialog
            {
                FileName = LocalName(files[0].Name), RestoreDirectory = true,
                Filter = "모든 파일 (*.*)|*.*", AddExtension = false, OverwritePrompt = false
            })
            {
                if (dialog.ShowDialog(this) != DialogResult.OK)
                    return;
                await Run("파일 다운로드 중…", async () =>
                {
                    await Task.Run(() => client.Get(files[0], dialog.FileName));
                    status.Text = "저장했습니다. " + dialog.FileName;
                });
            }
        }

        private async Task PreviewSelected()
        {
            var files = SelectedFiles();
            if (busy || files.Length != 1)
                return;
            string name = LocalName(files[0].Name);
            string extension = Path.GetExtension(name);
            if (extension.Length != 0 && AssocIsDangerous(extension))
            {
                ShowError("Windows에서 실행 위험이 있는 파일 형식입니다. 저장 기능을 이용하세요.");
                return;
            }
            string path = null;
            await Run("읽기 전용 복사본 다운로드 중…", async () =>
            {
                string copy = await Task.Run(() => DownloadPreview(files[0], name));
                File.SetAttributes(copy, File.GetAttributes(copy) | FileAttributes.ReadOnly);
                path = copy;
                status.Text = "읽기 전용 복사본을 받았습니다. " + name;
            });
            if (path != null)
                TryLocal(() => OpenFile(path));
        }

        private void DragDeviceFiles()
        {
            if (busy || !mounted)
                return;
            DeviceFile[] files = SelectedFiles();
            if (files.Length == 0)
                return;

            busy = true;
            status.Text = "Windows 탐색기나 바탕 화면에 파일을 놓으세요.";
            UpdateControls();
            try
            {
                var names = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                var data = new DeviceFileDrop(files.Select(file =>
                {
                    string name = LocalName(file.Name);
                    string uniqueName = name;
                    for (int suffix = 2; !names.Add(uniqueName); suffix++)
                        uniqueName = Path.GetFileNameWithoutExtension(name) + " (" + suffix + ")" + Path.GetExtension(name);
                    return uniqueName;
                }).ToArray(), files.Select(file => file.Size).ToArray(), index =>
                {
                    status.Text = "다운로드 중  ·  " + files[index].Name;
                    status.GetCurrentParent()?.Update();
                    using (var output = new MemoryStream())
                    {
                        client.Get(files[index], output);
                        return output.ToArray();
                    }
                });
                DragDropEffects result;
                try
                {
                    result = device.DoDragDrop(data, DragDropEffects.Copy);
                }
                finally
                {
                    data.EndDrag();
                }
                if (data.Error != null)
                    HandleOperationError(data.Error);
                else
                    status.Text = result == DragDropEffects.Copy ? "파일을 내보냈습니다." : "드래그를 취소했습니다.";
            }
            catch (Exception error)
            {
                HandleOperationError(error);
            }
            finally
            {
                busy = false;
                UpdateControls();
            }
        }

        private string DownloadPreview(DeviceFile file, string name)
        {
            string directory = Path.Combine(Path.GetTempPath(), "NorExplorer", Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(directory);
            string path = Path.Combine(directory, name);
            try
            {
                client.Get(file, path);
                return path;
            }
            catch
            {
                Directory.Delete(directory);
                throw;
            }
        }

        private static string LocalName(string name)
        {
            foreach (char invalid in Path.GetInvalidFileNameChars())
                name = name.Replace(invalid, '_');
            name = name.TrimEnd(' ', '.');
            if (name.Length == 0)
                return "파일";
            if (Regex.IsMatch(name, @"\A(CON|CONIN\$|CONOUT\$|PRN|AUX|NUL|COM[0-9¹²³]|LPT[0-9¹²³]) *(\.|\z)", RegexOptions.IgnoreCase))
                return "_" + name;
            return name;
        }

        private bool CanUpload(IDataObject data)
        {
            return !busy && mounted && data != null && data.GetDataPresent(DataFormats.FileDrop);
        }

        private void DeviceDragOver(object sender, DragEventArgs e)
        {
            e.Effect = CanUpload(e.Data) ? e.AllowedEffect & DragDropEffects.Copy : DragDropEffects.None;
        }

        private async Task Run(string message, Func<Task> action)
        {
            if (busy)
                return;
            busy = true;
            status.Text = message;
            UpdateControls();
            try
            {
                await action();
            }
            catch (Exception error)
            {
                HandleOperationError(error);
            }
            finally
            {
                busy = false;
                UpdateControls();
            }
        }

        private void HandleOperationError(Exception error)
        {
            if (client != null && (client.TransferPending || error is TimeoutException || error is EndOfStreamException))
                Disconnect();
            if (error is DeviceException && ((DeviceException)error).Status == 3)
            {
                mounted = false;
                SetDeviceFiles(new DeviceFile[0]);
            }
            ShowError(error.Message);
        }

        private void TryLocal(Action action)
        {
            try { action(); }
            catch (Exception error) { ShowError(error.Message); }
        }

        private void ShowError(string message)
        {
            status.Text = message;
            MessageBox.Show(this, message, Text, MessageBoxButtons.OK, MessageBoxIcon.Warning);
        }

        private static void OpenFile(string path)
        {
            using (Process process = Process.Start(new ProcessStartInfo(path) { UseShellExecute = true })) { }
        }

        [DllImport("shlwapi.dll", ExactSpelling = true, CharSet = CharSet.Unicode)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool AssocIsDangerous(string association);
    }
}
