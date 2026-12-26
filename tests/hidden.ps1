# Runs a program on its own Windows desktop, so a test game never takes the screen, the keyboard focus or the mouse.
# The game ends when this script does, whatever ends it. Prints the game's process id.
param([Parameter(Mandatory)][string]$Exe, [string]$Arguments = "")
$ErrorActionPreference = "Stop"
Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.IO;
using System.Runtime.InteropServices;
public static class Hidden {
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct StartupInfo {
        public int cb; public string reserved, desktop, title; public int x, y, w, h, cx, cy, fill, flags; public short show, reserved2;
        public IntPtr reserved3, input, output, error;
    }
    [StructLayout(LayoutKind.Sequential)] struct ProcessInfo { public IntPtr process, thread; public int pid, tid; }
    [StructLayout(LayoutKind.Sequential)]
    struct JobLimits {
        public long processTime, jobTime; public uint flags; public UIntPtr min, max; public uint active; public UIntPtr affinity; public uint priority, scheduling;
        public ulong io1, io2, io3, io4, io5, io6; public UIntPtr processMemory, jobMemory, peakProcess, peakJob;
    }
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateDesktopW(string name, IntPtr device, IntPtr mode, int flags, uint access, IntPtr security);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern bool CreateProcessW(string app, string line, IntPtr a, IntPtr b, bool inherit, uint flags, IntPtr env, string dir, ref StartupInfo si, out ProcessInfo pi);
    [DllImport("kernel32.dll", SetLastError = true)] static extern IntPtr CreateJobObjectW(IntPtr security, IntPtr name);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool SetInformationJobObject(IntPtr job, int kind, ref JobLimits limits, int size);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool AssignProcessToJobObject(IntPtr job, IntPtr process);
    [DllImport("kernel32.dll")] static extern uint ResumeThread(IntPtr thread);
    [DllImport("kernel32.dll")] static extern uint WaitForSingleObject(IntPtr handle, uint ms);
    [DllImport("kernel32.dll")] static extern bool GetExitCodeProcess(IntPtr process, out int code);
    [DllImport("kernel32.dll")] static extern bool TerminateProcess(IntPtr process, int code);
    static void Check(bool ok) { if (!ok) throw new Win32Exception(Marshal.GetLastWin32Error()); }
    public static int Run(string exe, string args) {
        string name = "seer-tests-" + System.Diagnostics.Process.GetCurrentProcess().Id;
        Check(CreateDesktopW(name, IntPtr.Zero, IntPtr.Zero, 0, 0x10000000, IntPtr.Zero) != IntPtr.Zero);
        IntPtr job = CreateJobObjectW(IntPtr.Zero, IntPtr.Zero); Check(job != IntPtr.Zero);
        var limits = new JobLimits { flags = 0x2000 };  // the game ends when the job's last handle closes
        Check(SetInformationJobObject(job, 9, ref limits, Marshal.SizeOf(limits)));
        var si = new StartupInfo { desktop = name }; si.cb = Marshal.SizeOf(si);
        ProcessInfo pi;
        // Suspended until it is in the job, and below normal priority so the PC stays comfortable to use.
        Check(CreateProcessW(exe, "\"" + exe + "\" " + args, IntPtr.Zero, IntPtr.Zero, false, 0x4 | 0x4000, IntPtr.Zero, Path.GetDirectoryName(exe), ref si, out pi));
        if (!AssignProcessToJobObject(job, pi.process)) { int e = Marshal.GetLastWin32Error(); TerminateProcess(pi.process, 1); throw new Win32Exception(e); }
        ResumeThread(pi.thread);
        Console.WriteLine(pi.pid); Console.Out.Flush();
        WaitForSingleObject(pi.process, 0xFFFFFFFF);
        int code; GetExitCodeProcess(pi.process, out code); return code;
    }
}
'@
exit [Hidden]::Run($Exe, $Arguments)
