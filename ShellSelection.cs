using System;
using System.Globalization;
using System.Runtime.InteropServices;

namespace ExplorerPathCopy
{
    internal static class ShellSelection
    {
        private const uint FileMapRead = 4;

        [DllImport("kernel32.dll", ExactSpelling = true)]
        private static extern IntPtr MapViewOfFile(IntPtr mapping, uint access, uint offsetHigh, uint offsetLow, UIntPtr bytes);

        [DllImport("kernel32.dll", ExactSpelling = true)]
        private static extern bool UnmapViewOfFile(IntPtr view);

        [DllImport("kernel32.dll", ExactSpelling = true)]
        private static extern bool CloseHandle(IntPtr handle);

        internal static string[] Read(string handleArgument, string lengthArgument)
        {
            long handleValue;
            int length;
            if (!Int64.TryParse(handleArgument, NumberStyles.None, CultureInfo.InvariantCulture, out handleValue)
                || handleValue == 0
                || !Int32.TryParse(lengthArgument, NumberStyles.None, CultureInfo.InvariantCulture, out length)
                || length <= 0 || length > Int32.MaxValue / sizeof(char))
                return new string[0];

            var handle = new IntPtr(handleValue);
            try
            {
                // 读取 Explorer 传来的匿名共享内存。路径之间以文件名中不可出现的 NUL 分隔。
                IntPtr view = MapViewOfFile(handle, FileMapRead, 0, 0, new UIntPtr((uint)(length * sizeof(char))));
                if (view == IntPtr.Zero)
                    return new string[0];

                try
                {
                    string payload = Marshal.PtrToStringUni(view, length);
                    return payload.Split(new[] { '\0' }, StringSplitOptions.RemoveEmptyEntries);
                }
                finally
                {
                    UnmapViewOfFile(view);
                }
            }
            finally
            {
                CloseHandle(handle);
            }
        }
    }
}
