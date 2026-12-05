// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: request guards (remote IP, Host, Origin / Sec-Fetch, bearer token, auth-failure lockout)
// and token-bucket rate limiters. Every failed check ends the request (see Mcp.cs OnHeaders for the order).
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Net;

namespace GpigMcp
{
    public sealed class TokenBucket
    {
        readonly double rate, burst;
        double tokens;
        long lastTicks;
        readonly object sync = new object();

        public TokenBucket(double perSecond, double burstSize)
        {
            rate = perSecond; burst = burstSize; tokens = burstSize;
            lastTicks = Stopwatch.GetTimestamp();
        }

        public bool Take(out int retryMs)
        {
            lock (sync)
            {
                long now = Stopwatch.GetTimestamp();
                tokens = Math.Min(burst, tokens + (now - lastTicks) * rate / Stopwatch.Frequency);
                lastTicks = now;
                if (tokens >= 1.0) { tokens -= 1.0; retryMs = 0; return true; }
                retryMs = (int)Math.Ceiling((1.0 - tokens) * 1000.0 / rate);
                return false;
            }
        }
    }

    public sealed class Guard
    {
        readonly Config cfg;
        readonly TokenStore token;
        readonly object sync = new object();
        readonly Queue<DateTime> failures = new Queue<DateTime>();
        DateTime lockedUntil = DateTime.MinValue;

        // Bridge-side limits (design §7.6). Proxy-side limits are defence in depth.
        public readonly TokenBucket ActBucket = new TokenBucket(5, 10);
        public readonly TokenBucket MemWriteBucket = new TokenBucket(2, 2);
        public readonly TokenBucket CaptureBucket = new TokenBucket(2, 4);

        public Guard(Config c, TokenStore t) { cfg = c; token = t; }

        public bool RemoteAllowed(IPAddress a)
        {
            if (a == null) return false;
            if (a.IsIPv4MappedToIPv6) a = a.MapToIPv4();
            foreach (IPAddress ok in cfg.AllowRemote) if (ok.Equals(a)) return true;
            return false;
        }

        public bool HostAllowed(string host)
        {
            if (host == null) return false;
            string exact = cfg.Bind + ":" + cfg.Port;
            if (string.Equals(host, exact, StringComparison.OrdinalIgnoreCase)) return true;
            if (cfg.Port == 80 && string.Equals(host, cfg.Bind, StringComparison.OrdinalIgnoreCase)) return true;
            return false;
        }

        public bool LockedOut()
        {
            lock (sync) return DateTime.UtcNow < lockedUntil;
        }

        // Returns true when the Authorization header carries the right bearer token.
        public bool CheckAuth(string authHeader, string remote)
        {
            if (LockedOut()) { Log.Limited("lockout", 10, "[auth] request from " + remote + " refused: auth lockout active"); return false; }
            bool ok = false;
            if (authHeader != null)
            {
                string h = authHeader.Trim();
                if (h.Length > 7 && string.Compare(h, 0, "Bearer ", 0, 7, StringComparison.OrdinalIgnoreCase) == 0)
                    ok = token.Matches(h.Substring(7).Trim());
            }
            if (ok) return true;
            lock (sync)
            {
                DateTime now = DateTime.UtcNow;
                failures.Enqueue(now);
                while (failures.Count > 0 && (now - failures.Peek()).TotalSeconds > 60) failures.Dequeue();
                if (failures.Count >= 5)
                {
                    lockedUntil = now.AddSeconds(60);
                    failures.Clear();
                    Log.Line("[auth] 5 failures within 60 s: every request gets 401 for 60 s");
                }
            }
            Log.Limited("authfail:" + remote, 60, "[auth] bad or missing bearer token from " + remote
                        + (authHeader == null ? " (no Authorization header)" : ""));
            return false;
        }
    }
}
