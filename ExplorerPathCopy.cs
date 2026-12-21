using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Windows.Forms;

[assembly: AssemblyProduct("ExplorerPathCopy")]
[assembly: AssemblyFileVersion("2.1.0.0")]

namespace ExplorerPathCopy
{
    internal static class Program
    {
        [STAThread]
        private static int Main(string[] args)
        {
            // 系统传入的是完整路径。开启新版路径处理，避免旧版 .NET 的 260 字符限制。
            AppContext.SetSwitch("Switch.System.IO.UseLegacyPathHandling", false);
            AppContext.SetSwitch("Switch.System.IO.BlockLongPaths", false);

            Application.EnableVisualStyles();
            Application.SetCompatibleTextRenderingDefault(false);

            if (args.Length == 2 && (args[0] == "absolute" || args[0] == "relative"))
                return CopySelection(new[] { args[1] }, args[0] == "relative", true) ? 0 : 1;

            if (args.Length == 4 && (args[0] == "--selection-absolute" || args[0] == "--selection-relative"))
            {
                string[] paths = ShellSelection.Read(args[1], args[2]);
                if (paths.Length != 0)
                    return CopySelection(paths, args[0] == "--selection-relative", args[3] == "1") ? 0 : 1;
            }
            return 1;
        }

        internal static bool CopySelection(string[] selectedPaths, bool relative, bool showUi)
        {
            if (!relative)
                return CopyPath(String.Join(Environment.NewLine, selectedPaths), null, showUi);
            if (!showUi)
                return false;

            List<RelativePath> rows = RelativePath.FromSelectedItems(selectedPaths);
            if (rows.Count == 0)
            {
                MessageBox.Show("所选项目没有共同的上级目录。", "复制相对路径",
                    MessageBoxButtons.OK, MessageBoxIcon.Information);
                return false;
            }

            using (var window = new RelativePathWindow(rows))
                window.ShowDialog();
            return true;
        }

        internal static bool CopyPath(string path, IWin32Window owner, bool showUi = true)
        {
            try
            {
                Clipboard.SetDataObject(path, true, 8, 75);
                return true;
            }
            catch (ExternalException)
            {
                if (showUi)
                    MessageBox.Show(owner, "剪贴板暂时无法写入，请重试。", "复制路径",
                        MessageBoxButtons.OK, MessageBoxIcon.Warning);
                return false;
            }
        }
    }

    internal sealed class RelativePath
    {
        internal readonly string BaseDirectory;
        internal readonly string Preview;
        private readonly string[] selectedPaths;
        private readonly int prefixLength;

        private RelativePath(string baseDirectory, string[] selectedPaths, int prefixLength)
        {
            BaseDirectory = baseDirectory;
            this.selectedPaths = selectedPaths;
            this.prefixLength = prefixLength;
            string firstPath = selectedPaths[0].Substring(prefixLength);
            Preview = selectedPaths.Length == 1 ? firstPath : String.Format("{0} 等 {1} 项", firstPath, selectedPaths.Length);
        }

        internal string GetCopyText()
        {
            return String.Join(Environment.NewLine, selectedPaths.Select(path => path.Substring(prefixLength)));
        }

        internal static List<RelativePath> FromSelectedItems(string[] selectedPaths)
        {
            var rows = new List<RelativePath>();
            if (selectedPaths.Length == 0)
                return rows;

            string[] paths = selectedPaths.Select(path => path.TrimEnd('\\')).ToArray();
            string root = Path.GetPathRoot(selectedPaths[0]);
            if (String.IsNullOrEmpty(root))
                return rows;

            string firstPath = paths[0];
            int rootLength = root.TrimEnd('\\').Length;
            int end = firstPath.Length;

            // 沿首个项目的父目录向上枚举。前缀包含反斜杠，避免把同名前缀目录误当成共同上级。
            while (end > rootLength)
            {
                end = firstPath.LastIndexOf('\\', end - 1);
                if (end < rootLength)
                    break;

                string prefix = firstPath.Substring(0, end + 1);
                if (paths.All(path => path.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)))
                {
                    string baseDirectory = end == rootLength ? root : firstPath.Substring(0, end);
                    rows.Add(new RelativePath(baseDirectory, paths, prefix.Length));
                }
            }

            return rows;
        }
    }

    internal sealed class RelativePathWindow : Form
    {
        private readonly ListView pathList;

        internal RelativePathWindow(IEnumerable<RelativePath> rows)
        {
            Text = "复制相对路径";
            Font = SystemFonts.MessageBoxFont;
            StartPosition = FormStartPosition.Manual;
            MinimizeBox = false;

            pathList = new ListView
            {
                Dock = DockStyle.Fill,
                View = View.Details,
                FullRowSelect = true,
                HideSelection = false,
                MultiSelect = false,
                ShowItemToolTips = true,
                HeaderStyle = ColumnHeaderStyle.Nonclickable,
                AccessibleName = "相对路径列表"
            };
            pathList.Columns.Add("基准目录");
            pathList.Columns.Add("相对路径");
            foreach (RelativePath row in rows)
            {
                var item = new ListViewItem(row.BaseDirectory);
                item.SubItems.Add(row.Preview);
                item.Tag = row;
                item.ToolTipText = row.BaseDirectory + Environment.NewLine + row.Preview;
                pathList.Items.Add(item);
            }

            Controls.Add(pathList);
            Rectangle area = Screen.FromPoint(Cursor.Position).WorkingArea;
            Size = new Size(Math.Min(860, area.Width), Math.Min(85 + pathList.Items.Count * 24, area.Height));
            Location = new Point(area.Left + (area.Width - Width) / 2, area.Top + (area.Height - Height) / 2);

            pathList.MouseClick += (sender, mouse) =>
            {
                if (mouse.Button == MouseButtons.Left)
                    CopyRow(pathList.GetItemAt(mouse.X, mouse.Y));
            };
            pathList.KeyDown += (sender, key) =>
            {
                if (key.KeyCode == Keys.Enter)
                {
                    key.SuppressKeyPress = true;
                    CopyRow(pathList.FocusedItem);
                }
                if (key.KeyCode == Keys.Escape)
                    Close();
            };
            pathList.ClientSizeChanged += (sender, args) => ResizeColumns();
            Shown += (sender, args) =>
            {
                ResizeColumns();
                pathList.Items[0].Selected = true;
                pathList.Items[0].Focused = true;
                pathList.Focus();
            };
        }

        private void ResizeColumns()
        {
            int availableWidth = Math.Max(0, pathList.ClientSize.Width - SystemInformation.VerticalScrollBarWidth);
            int baseWidth = availableWidth / 2;
            pathList.Columns[0].Width = baseWidth;
            pathList.Columns[1].Width = availableWidth - baseWidth;
        }

        private void CopyRow(ListViewItem item)
        {
            if (item != null && Program.CopyPath(((RelativePath)item.Tag).GetCopyText(), this))
                Close();
        }
    }
}
