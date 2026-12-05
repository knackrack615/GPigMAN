// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge (gpigmcp.exe): serves MCP "Streamable HTTP" on one IPv4 address of this PC (127.0.0.1 or a LAN
// address) for the allowed MCP clients and forwards tool calls to the GPigMAN pipe inside G-Force.
// C# 5 subset, .NET Framework 4.8, framework assemblies only (mscorlib, System, System.Core, System.Drawing).
using System;
using System.Diagnostics;
using System.IO;
using System.Net.Sockets;
using System.Threading;

namespace GpigMcp
{
    public static class Program
    {
        public const string Version = "1.0.0";

        static readonly ManualResetEvent stopEvt = new ManualResetEvent(false);
        static string stopReason = "";

        static void Usage()
        {
            Console.WriteLine("gpigmcp " + Version + " - GPigMAN MCP bridge (G-Force <-> your MCP client)");
            Console.WriteLine();
            Console.WriteLine("  gpigmcp.exe [--config <ini>] [--game-pid <pid>]   run the bridge (default config: gpigmcp.ini next to the exe)");
            Console.WriteLine("  gpigmcp.exe --selftest [--config <ini>]          run against a built-in fake game (no G-Force needed)");
            Console.WriteLine("  gpigmcp.exe --new-token                          create a new bearer token (run as the desktop user)");
            Console.WriteLine("  gpigmcp.exe --token-hash                         print the token's SHA-256 prefix");
            Console.WriteLine("  gpigmcp.exe --stop                               stop a running bridge");
            Console.WriteLine("  --token-file <path> overrides TokenFile from the ini.");
        }

        public static int Main(string[] args)
        {
            string cfgPath = null, tokenOverride = null;
            int gamePid = 0;
            bool selftest = false, newToken = false, tokenHash = false, stop = false;
            for (int i = 0; i < args.Length; i++)
            {
                string a = args[i];
                switch (a)
                {
                    case "--config": if (++i >= args.Length) { Usage(); return 1; } cfgPath = args[i]; break;
                    case "--token-file": if (++i >= args.Length) { Usage(); return 1; } tokenOverride = args[i]; break;
                    case "--game-pid":
                        if (++i >= args.Length || !int.TryParse(args[i], out gamePid) || gamePid <= 0) { Usage(); return 1; }
                        break;
                    case "--selftest": selftest = true; break;
                    case "--new-token": newToken = true; break;
                    case "--token-hash": tokenHash = true; break;
                    case "--stop": stop = true; break;
                    case "--version": Console.WriteLine(Version); return 0;
                    case "--help": case "-h": case "/?": Usage(); return 0;
                    default: Console.Error.WriteLine("unknown argument: " + a); Usage(); return 1;
                }
            }

            string exeDir = AppDomain.CurrentDomain.BaseDirectory;
            if (cfgPath == null) cfgPath = Path.Combine(exeDir, "gpigmcp.ini");

            if (stop)
            {
                try
                {
                    using (EventWaitHandle h = EventWaitHandle.OpenExisting("Local\\gpigmcp-stop")) h.Set();
                    Console.WriteLine("stop signalled");
                    return 0;
                }
                catch (Exception e) { Console.Error.WriteLine("no running bridge found (" + e.Message + ")"); return 3; }
            }

            string cerr;
            Config cfg = Config.Load(cfgPath, out cerr);
            if (cfg == null)
            {
                if (!newToken && !tokenHash) { Console.Error.WriteLine("config: " + cerr); return 2; }
                cfg = new Config();   // token commands work without an ini (default TokenFile)
                cfg.TokenFile = Environment.ExpandEnvironmentVariables(cfg.TokenFile);
            }
            if (tokenOverride != null) cfg.TokenFile = Environment.ExpandEnvironmentVariables(tokenOverride);
            Log.Init(exeDir, cfg.LogEnabled);

            if (newToken) return TokenStore.CreateNew(cfg.TokenFile);
            if (tokenHash)
            {
                TokenStore ts = new TokenStore();
                string te = ts.Load(cfg.TokenFile);
                if (te != null) { Console.Error.WriteLine(te); return 2; }
                Console.WriteLine(ts.HashPrefix);
                return 0;
            }

            Mutex single = null;
            try
            {
                bool created;
                single = new Mutex(true, "Local\\gpigmcp", out created);
                if (!created) { Console.Error.WriteLine("gpigmcp is already running (use --stop)"); return 3; }
            }
            catch (Exception e) { Log.Line("[main] single-instance mutex unavailable: " + e.Message); }

            Log.Line("[main] gpigmcp " + Version + (selftest ? " SELFTEST" : "") + " starting, config " + cfgPath
                     + ", pid " + Process.GetCurrentProcess().Id + (gamePid > 0 ? ", game pid " + gamePid : ""));
            foreach (string w in cfg.Warnings) Log.Line("[config] " + w);

            TokenStore token = new TokenStore();
            string terr = token.Load(cfg.TokenFile);
            if (terr != null) { Log.Line("[main] " + terr); return 2; }
            Log.Line("[main] token loaded from " + cfg.TokenFile + " (sha256 prefix " + token.HashPrefix + ")");

            string berr = cfg.ValidateBind();
            if (berr != null) { Log.Line("[main] " + berr); return 4; }

            FakeGame fake = null;
            if (selftest)
            {
                fake = new FakeGame();
                if (TokenStore.IsWindows) cfg.Pipe = "gpigman-selftest-" + Process.GetCurrentProcess().Id;
            }
            PipeClient pipe = new PipeClient(cfg, gamePid);
            if (fake != null)
            {
                if (TokenStore.IsWindows) { fake.StartNamedPipe(cfg.Pipe); pipe.SelfTestPipe = true; }
                else pipe.TestConnector = fake.ConnectMemory;
            }

            ToolCatalog catalog = new ToolCatalog(cfg, Path.Combine(exeDir, selftest ? "describe-cache-selftest.json" : "describe-cache.json"));
            catalog.LoadCache();
            pipe.OnDescribe = delegate (JValue d) { catalog.Update(d, pipe.Hello); };

            Guard guard = new Guard(cfg, token);
            McpServer mcp = new McpServer(cfg, guard, pipe, catalog);
            mcp.TokenHashPrefix = token.HashPrefix;
            HttpServer http = new HttpServer(cfg, guard, mcp);
            mcp.Http = http;
            try { http.Start(); }
            catch (SocketException e)
            {
                Log.Line("[main] cannot listen on " + cfg.Bind + ":" + cfg.Port + ": " + e.Message + " (port in use? another gpigmcp?)");
                return 4;
            }
            pipe.Start();
            mcp.Start();

            try { Console.CancelKeyPress += delegate (object s, ConsoleCancelEventArgs e) { e.Cancel = true; RequestStop("Ctrl+C"); }; }
            catch (Exception e) { Log.Line("[main] no console Ctrl+C handler (" + e.Message + ")"); }
            StartStopEventWatcher();
            if (gamePid > 0) StartGameWatcher(gamePid);

            stopEvt.WaitOne();
            Log.Line("[main] stopping: " + stopReason);
            mcp.Stop();
            http.Stop();
            pipe.Stop("bridge stopping");
            if (single != null) { try { single.ReleaseMutex(); } catch (Exception) { } }
            Log.Line("[main] stopped");
            return 0;
        }

        public static void RequestStop(string why)
        {
            lock (stopEvt)
            {
                if (stopReason.Length == 0) stopReason = why;
            }
            stopEvt.Set();
        }

        static void StartStopEventWatcher()
        {
            EventWaitHandle h;
            try
            {
                bool created;
                h = new EventWaitHandle(false, EventResetMode.ManualReset, "Local\\gpigmcp-stop", out created);
                h.Reset();
            }
            catch (Exception e) { Log.Line("[main] named stop event unavailable (" + e.Message + "); --stop will not work"); return; }
            Thread t = new Thread(delegate ()
            {
                h.WaitOne();
                RequestStop("--stop");
            });
            t.IsBackground = true;
            t.Name = "stop-event";
            t.Start();
        }

        static void StartGameWatcher(int pid)
        {
            Process p;
            try { p = Process.GetProcessById(pid); }
            catch (Exception) { RequestStop("--game-pid " + pid + " is not running"); return; }
            Thread t = new Thread(delegate ()
            {
                try { p.WaitForExit(); } catch (Exception) { }
                RequestStop("the game (pid " + pid + ") exited");
            });
            t.IsBackground = true;
            t.Name = "game-watch";
            t.Start();
        }
    }
}
