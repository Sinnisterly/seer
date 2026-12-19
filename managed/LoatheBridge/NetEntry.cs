// Entry point for .NET (CoreCLR) games such as Godot C# games. Seer's native side
// calls Boot through ICLRRuntimeHost::ExecuteInDefaultAppDomain with the address of
// a two pointer table, in hex. Boot writes the Handle and Free functions there.
// Handle takes a UTF-8 JSON request and returns UTF-8 JSON that the caller frees with Free.
#if SEER_DOTNET
using System;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;

namespace Loathe.Bridge
{
    public static class NetEntry
    {
        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        delegate IntPtr HandleFn(IntPtr request, int length);

        [UnmanagedFunctionPointer(CallingConvention.StdCall)]
        delegate void FreeFn(IntPtr text);

        // Kept in static fields so the garbage collector never frees them.
        static HandleFn handle;
        static FreeFn free;

        public static int Boot(string table)
        {
            try
            {
                long addr = long.Parse(table, NumberStyles.HexNumber, CultureInfo.InvariantCulture);
                handle = Handle;
                free = Free;
                Marshal.WriteIntPtr(new IntPtr(addr), Marshal.GetFunctionPointerForDelegate(handle));
                Marshal.WriteIntPtr(new IntPtr(addr + IntPtr.Size), Marshal.GetFunctionPointerForDelegate(free));
                try { Entry.Start(); } catch { }
                return 1;
            }
            catch
            {
                return 0;
            }
        }

        static IntPtr Handle(IntPtr request, int length)
        {
            string reply;
            try
            {
                var bytes = new byte[length];
                Marshal.Copy(request, bytes, 0, length);
                reply = Entry.Handle(Encoding.UTF8.GetString(bytes));
            }
            catch (Exception e)
            {
                reply = Json.Write(J.Obj("error", e.Message));
            }
            var outBytes = Encoding.UTF8.GetBytes(reply);
            var p = Marshal.AllocHGlobal(outBytes.Length + 1);
            Marshal.Copy(outBytes, 0, p, outBytes.Length);
            Marshal.WriteByte(p, outBytes.Length, 0);
            return p;
        }

        static void Free(IntPtr text)
        {
            if (text != IntPtr.Zero) Marshal.FreeHGlobal(text);
        }
    }
}
#endif
