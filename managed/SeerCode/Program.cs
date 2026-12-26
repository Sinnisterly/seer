// Seer's C# reader. Seer starts it when someone opens C# code and sends one JSON request per
// line on stdin; each gets one JSON line on stdout. It reads assemblies from the game's folder
// and nothing else: no writing, no network.
using System;
using System.Collections.Generic;
using System.IO;
using System.Text;
using Loathe.Bridge;

namespace Loathe.Code
{
    static class Program
    {
        const int MaxRequest = 32 * 1024;

        static int Main()
        {
            var input = new StreamReader(Console.OpenStandardInput(), new UTF8Encoding(false));
            var output = new StreamWriter(Console.OpenStandardOutput(), new UTF8Encoding(false)) { NewLine = "\n" };
            var line = new StringBuilder();
            for (int c; (c = input.Read()) >= 0;)
            {
                if (c != '\n')
                {
                    if (line.Length >= MaxRequest) return 1;  // not from Seer
                    line.Append((char)c);
                    continue;
                }
                output.WriteLine(Json.Write(Answer(line.ToString())));
                output.Flush();
                line.Length = 0;
            }
            return 0;
        }

        static Dictionary<string, object> Answer(string text)
        {
            long id = 0;
            try
            {
                var a = Json.Parse(text) as Dictionary<string, object>;
                if (a == null) throw new ArgumentException("that is not a request");
                id = J.Num(a, "id");
                var reply = Reader.Read(a);
                reply["id"] = id;
                reply["ok"] = true;
                return reply;
            }
            catch (Exception e)
            {
                return J.Obj("id", id, "ok", false, "note", e.Message);
            }
        }
    }
}
