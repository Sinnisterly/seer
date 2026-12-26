// Entry point the native runtime calls. Start() once after loading, then
// Handle(json) for every dashboard request. Unity only allows most of its API on
// the main thread, so requests are queued and run there by Pump.
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading;

namespace Loathe.Bridge
{
    public static class Entry
    {
        public static void Start()
        {
            Pump.Install();
        }

        public static string Handle(string request)
        {
            try
            {
                // Not JSON: the native side asks this every millisecond while the game thread waits.
                if (request == "drain")
                {
                    Pump.Drain();
                    return "";
                }
                var req = Json.Parse(request) as Dictionary<string, object>;
                if (req == null) return Error("request must be a JSON object");
                string op = J.Str(req, "op");
                var args = J.Sub(req, "args");
                Pump.Request = J.Num(req, "call");
                // These do their own threading: reflection stays off the game's main thread.
                object result = OffThread.Contains(op) ? Dispatch(op, args) : Pump.Run(() => Dispatch(op, args));
                return Json.Write(J.Obj("result", result));
            }
            catch (Exception e)
            {
                var inner = e is System.Reflection.TargetInvocationException && e.InnerException != null ? e.InnerException : e;
                return Error(inner.Message);
            }
        }

        static readonly HashSet<string> OffThread = new HashSet<string> { "search", "discover", "menu.update", "menu.poll", "dump", "types", "usedby", "classid", "gamethread" };

        static string Error(string message)
        {
            return Json.Write(J.Obj("error", message));
        }

        static object Dispatch(string op, Dictionary<string, object> a)
        {
            switch (op)
            {
                case "ping": return "pong";
                case "gamethread": Pump.SetHook(ulong.Parse(J.Str(a, "hook"))); return J.Obj("ok", true);
                case "tree": return Explorer.Tree(a);
                case "inspect": return Explorer.Inspect(a);
                case "set": return Explorer.Set(a);
                case "invoke": return Explorer.Invoke(a);
                case "classes": return Explorer.Classes(a);
                case "livetypes": return Explorer.LiveTypes();
                case "class": return Explorer.ClassInfo(a);
                case "script.chain": return Explorer.ScriptChain(a);
                case "script.find": return Explorer.ScriptFind(a);
                case "bindings": return Bindings.Check(J.Sub(a, "bindings"));
                case "layouts": return Bindings.Layouts(J.Sub(a, "bindings"));
                case "ref.owner": return Refs.Owner(J.Sub(a, "ref"));
                case "ref.read": return Refs.Read(J.Sub(a, "ref"));
                case "ref.write": return J.Obj("ok", Refs.Write(J.Sub(a, "ref"), a.ContainsKey("value") ? a["value"] : null));
                case "ref.call": return Refs.Call(J.Sub(a, "ref"), a.ContainsKey("args") ? a["args"] as List<object> : null);
                case "locate": return Refs.Locate(a);
                case "ref.many":
                {
                    var outp = new List<object>();
                    var refs = a.ContainsKey("refs") ? a["refs"] as List<object> : null;
                    if (refs != null)
                        foreach (var r in refs)
                        {
                            try { outp.Add(Refs.Read(r as Dictionary<string, object>)); }
                            catch { outp.Add(null); }
                        }
                    return outp;
                }
                case "fields": return FieldScan.Run(a);
                case "cursor": return GameCursor.Set(J.Bool(a, "free"));
                case "info": return GameInfo.Read();
                case "display": return GameInfo.Display();
                case "ref.skip": return J.Obj("ok", Skips.Set(J.Sub(a, "ref"), J.Bool(a, "on")));
                case "search": return Discover.Search(a);
                case "discover": return Discover.Run(a);
#if SEER_DOTNET
                case "menu.update": return GodotMenu.Update(a);
                case "menu.poll": return GodotMenu.Poll();
#else
                case "menu.update": return Overlay.Update(a);
                case "menu.poll": return Overlay.Poll();
#endif
                case "world.camera": case "world.things": case "world.player": case "world.move":
                case "world.look": case "world.rows": case "world.picture": case "world.bases": case "world.others": return World.Run(op, a);
                case "dump": return Dumper.Run(a);
                case "types": return Dumper.Types(a);
                case "usedby": return UsedBy.Find(a);
                case "code": return Code.Find(a);
                case "trace.targets": return Trace.Targets(a);
                case "classid": return Dumper.ClassId(a);
                default: throw new ArgumentException("unknown op " + op);
            }
        }
    }

    // Runs work on the game's main thread. Unity: Application.onBeforeRender, with
    // Camera.onPreCull as a fallback for very old versions. Godot: SceneTree.ProcessFrame.
    // Plain .NET games have no main loop we know of, so work runs on the caller's thread.
    public static class Pump
    {
        class Job
        {
            public Func<object> Work;
            public long Request;
            public bool Cancelled;
            public bool Started;
            public object Result;
            public Exception Error;
            public readonly ManualResetEvent Done = new ManualResetEvent(false);
        }

        static readonly Queue<Job> Jobs = new Queue<Job>();
        static int mainThread = -1;
        static volatile bool installed;
        static volatile bool receivedFrame;

        // The native request this thread is handling.
        [ThreadStatic] public static long Request;

        // main_thread::bridge_event in the runtime: 0 this is the game thread, 1 and 2 around a job.
        [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
        public delegate void Hook(int what, long request);

        static volatile Hook hook;
        static int reportedThread = -1;

        public static void SetHook(ulong value)
        {
            // new IntPtr(long) refuses addresses above 2 GB in a 32-bit game.
            var address = IntPtr.Size == 4 ? new IntPtr(unchecked((int)value)) : new IntPtr((long)value);
            reportedThread = -1;
            hook = (Hook)Marshal.GetDelegateForFunctionPointer(address, typeof(Hook));
        }

        static void Report(Hook to, int what, long request)
        {
            try { if (to != null) to(what, request); } catch { }
        }

        // For a game thread that is waiting in native code: runs the queue now.
        public static void Drain()
        {
            if (OnMainThread) Tick();
        }

        public static bool HasFrame { get { return receivedFrame; } }
        public static bool OnMainThread { get { return Thread.CurrentThread.ManagedThreadId == mainThread; } }

        public static void Install()
        {
            if (installed) return;
            if (GodotApi.Present)
            {
                try { installed = GodotApi.HookFrames(typeof(Pump).GetMethod("Tick")); } catch { }
                return;
            }
            var app = Unity.T("UnityEngine.Application");
            var ev = app != null ? app.GetEvent("onBeforeRender") : null;
            if (ev != null)
            {
                var d = Delegate.CreateDelegate(ev.EventHandlerType, typeof(Pump).GetMethod("Tick"));
                ev.AddEventHandler(null, d);
                installed = true;
                return;
            }
            var cam = Unity.T("UnityEngine.Camera");
            var field = cam != null ? cam.GetField("onPreCull") : null;
            if (field != null)
            {
                var d = Delegate.CreateDelegate(field.FieldType, typeof(Pump).GetMethod("TickCamera"));
                field.SetValue(null, Delegate.Combine((Delegate)field.GetValue(null), d));
                installed = true;
            }
        }

        public static void TickCamera(object camera)
        {
            Tick();
        }

        public static void Tick()
        {
            mainThread = Thread.CurrentThread.ManagedThreadId;
            receivedFrame = true;
            var to = hook;
            if (to != null && reportedThread != mainThread)
            {
                reportedThread = mainThread;
                Report(to, 0, 0);
            }
            // Keep each frame cheap: at most a few jobs and about 8 ms.
            var start = DateTime.UtcNow;
            for (int n = 0; n < 16; n++)
            {
                Job job;
                lock (Jobs)
                {
                    if (Jobs.Count == 0) return;
                    job = Jobs.Dequeue();
                    if (job.Cancelled) continue;
                    job.Started = true;
                }
                Report(to, 1, job.Request);
                try { job.Result = job.Work(); }
                catch (Exception e) { job.Error = e; }
                finally { Report(to, 2, job.Request); }
                job.Done.Set();
                if ((DateTime.UtcNow - start).TotalMilliseconds > 8) return;
            }
        }

        public static object Run(Func<object> work)
        {
            if (!installed) Install();  // Godot's scene tree may not have existed at start
            if (OnMainThread) return work();
            if (!installed && !GodotApi.Present && Unity.T("UnityEngine.Application") == null)
                return work(); // Plain .NET hosts do not have an engine frame loop.
            if (!installed || !receivedFrame)
                throw new InvalidOperationException("Waiting for an engine frame. Try again when loading finishes.");
            var job = new Job { Work = work, Request = Request };
            lock (Jobs) Jobs.Enqueue(job);
            if (!job.Done.WaitOne(5000))
            {
                lock (Jobs)
                {
                    if (!job.Started)
                    {
                        job.Cancelled = true;
                        job.Work = null;
                        job.Done.Dispose();
                        throw new TimeoutException("The game did not respond in five seconds. The queued operation was cancelled.");
                    }
                }
                throw new TimeoutException("Operation already started. Its result is unknown. Check the game before retrying.");
            }
            if (job.Error != null) throw job.Error;
            return job.Result;
        }
    }
}
