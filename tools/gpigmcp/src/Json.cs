// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: hand-written strict JSON (RFC 8259) DOM, parser and writer.
// C# 5 subset, framework assemblies only. No third-party code.
//
// Parser rules: one value per document, depth cap, no comments, no trailing commas, no leading zeros,
// no raw control characters in strings, duplicate object keys rejected (no parser differential between
// the bridge and the proxy: the bridge re-serialises from this DOM before forwarding).
// Numbers keep their exact source text, so int64 values and hex-free addresses survive a round trip.
using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace GpigMcp
{
    public enum JType { Null, Bool, Number, String, Array, Object }

    public sealed class JsonException : Exception
    {
        public JsonException(string msg) : base(msg) { }
    }

    public sealed class JValue
    {
        public JType Type;
        public bool BoolValue;
        public string Text;                                   // string value, or the raw number text
        public List<JValue> Items;                            // array elements
        public List<KeyValuePair<string, JValue>> Members;    // object members in order
        Dictionary<string, int> index;                        // object key -> position in Members

        JValue(JType t) { Type = t; }

        // ---- constructors ----
        public static JValue Null() { return new JValue(JType.Null); }
        public static JValue From(bool b) { JValue v = new JValue(JType.Bool); v.BoolValue = b; return v; }
        public static JValue From(string s)
        {
            if (s == null) return Null();
            JValue v = new JValue(JType.String); v.Text = s; return v;
        }
        public static JValue From(long n)
        {
            JValue v = new JValue(JType.Number); v.Text = n.ToString(CultureInfo.InvariantCulture); return v;
        }
        public static JValue From(int n) { return From((long)n); }
        public static JValue From(double d)
        {
            if (double.IsNaN(d) || double.IsInfinity(d)) return Null();
            JValue v = new JValue(JType.Number); v.Text = d.ToString("R", CultureInfo.InvariantCulture); return v;
        }
        internal static JValue RawNumber(string raw) { JValue v = new JValue(JType.Number); v.Text = raw; return v; }
        public static JValue NewObject()
        {
            JValue v = new JValue(JType.Object);
            v.Members = new List<KeyValuePair<string, JValue>>();
            v.index = new Dictionary<string, int>(StringComparer.Ordinal);
            return v;
        }
        public static JValue NewArray() { JValue v = new JValue(JType.Array); v.Items = new List<JValue>(); return v; }

        // ---- type tests ----
        public bool IsNull { get { return Type == JType.Null; } }
        public bool IsString { get { return Type == JType.String; } }
        public bool IsNumber { get { return Type == JType.Number; } }
        public bool IsBool { get { return Type == JType.Bool; } }
        public bool IsObject { get { return Type == JType.Object; } }
        public bool IsArray { get { return Type == JType.Array; } }

        // ---- object access ----
        public int Count
        {
            get
            {
                if (Type == JType.Object) return Members.Count;
                if (Type == JType.Array) return Items.Count;
                return 0;
            }
        }
        public bool Has(string key)
        {
            return Type == JType.Object && index.ContainsKey(key);
        }
        public JValue Get(string key)
        {
            if (Type != JType.Object) return null;
            int i;
            return index.TryGetValue(key, out i) ? Members[i].Value : null;
        }
        public JValue Set(string key, JValue v)
        {
            if (Type != JType.Object) throw new InvalidOperationException("not an object");
            if (v == null) v = Null();
            int i;
            if (index.TryGetValue(key, out i)) Members[i] = new KeyValuePair<string, JValue>(key, v);
            else { index[key] = Members.Count; Members.Add(new KeyValuePair<string, JValue>(key, v)); }
            return this;
        }
        public JValue Set(string key, string s) { return Set(key, From(s)); }
        public JValue Set(string key, long n) { return Set(key, From(n)); }
        public JValue Set(string key, int n) { return Set(key, From((long)n)); }
        public JValue Set(string key, bool b) { return Set(key, From(b)); }
        public JValue Set(string key, double d) { return Set(key, From(d)); }
        public bool Remove(string key)
        {
            if (Type != JType.Object) return false;
            int i;
            if (!index.TryGetValue(key, out i)) return false;
            Members.RemoveAt(i);
            index.Clear();
            for (int k = 0; k < Members.Count; k++) index[Members[k].Key] = k;
            return true;
        }
        internal bool AddMemberUnique(string key, JValue v)
        {
            if (index.ContainsKey(key)) return false;
            index[key] = Members.Count;
            Members.Add(new KeyValuePair<string, JValue>(key, v));
            return true;
        }

        // ---- array access ----
        public JValue Add(JValue v)
        {
            if (Type != JType.Array) throw new InvalidOperationException("not an array");
            Items.Add(v ?? Null());
            return this;
        }
        public JValue Add(string s) { return Add(From(s)); }
        public JValue Add(long n) { return Add(From(n)); }

        // ---- scalar access ----
        public string AsString(string def)
        {
            return Type == JType.String ? Text : def;
        }
        public bool AsBool(bool def)
        {
            return Type == JType.Bool ? BoolValue : def;
        }
        public bool TryGetLong(out long n)
        {
            n = 0;
            if (Type != JType.Number) return false;
            if (long.TryParse(Text, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out n)) return true;
            double d;
            if (double.TryParse(Text, NumberStyles.Float, CultureInfo.InvariantCulture, out d)
                && !double.IsInfinity(d) && Math.Floor(d) == d && d >= -9.2e18 && d <= 9.2e18)
            { n = (long)d; return true; }
            return false;
        }
        public bool TryGetDouble(out double d)
        {
            d = 0;
            if (Type != JType.Number) return false;
            return double.TryParse(Text, NumberStyles.Float, CultureInfo.InvariantCulture, out d) && !double.IsInfinity(d);
        }
        public long AsLong(long def)
        {
            long n;
            return TryGetLong(out n) ? n : def;
        }
        public bool IsIntegral
        {
            get { long n; return TryGetLong(out n); }
        }

        public JValue Clone()
        {
            switch (Type)
            {
                case JType.Object:
                    {
                        JValue o = NewObject();
                        foreach (KeyValuePair<string, JValue> m in Members) o.Set(m.Key, m.Value.Clone());
                        return o;
                    }
                case JType.Array:
                    {
                        JValue a = NewArray();
                        foreach (JValue it in Items) a.Add(it.Clone());
                        return a;
                    }
                case JType.Bool: return From(BoolValue);
                case JType.Number: return RawNumber(Text);
                case JType.String: return From(Text);
                default: return Null();
            }
        }

        public string ToJson() { return JsonWriter.Write(this); }
        public override string ToString() { return ToJson(); }

        // Deep equality used by JSON-Schema enum/const checks (numbers compare by value).
        public static bool DeepEquals(JValue a, JValue b)
        {
            if (a == null || b == null) return a == b;
            if (a.Type != b.Type) return false;
            switch (a.Type)
            {
                case JType.Null: return true;
                case JType.Bool: return a.BoolValue == b.BoolValue;
                case JType.String: return string.Equals(a.Text, b.Text, StringComparison.Ordinal);
                case JType.Number:
                    {
                        long x, y;
                        if (a.TryGetLong(out x) && b.TryGetLong(out y)) return x == y;
                        double dx, dy;
                        return a.TryGetDouble(out dx) && b.TryGetDouble(out dy) && dx == dy;
                    }
                case JType.Array:
                    if (a.Items.Count != b.Items.Count) return false;
                    for (int i = 0; i < a.Items.Count; i++) if (!DeepEquals(a.Items[i], b.Items[i])) return false;
                    return true;
                default:
                    if (a.Members.Count != b.Members.Count) return false;
                    foreach (KeyValuePair<string, JValue> m in a.Members)
                        if (!DeepEquals(m.Value, b.Get(m.Key))) return false;
                    return true;
            }
        }
    }

    public static class JsonParser
    {
        public const int DefaultMaxDepth = 64;

        public static readonly UTF8Encoding StrictUtf8 = new UTF8Encoding(false, true);

        // Parses UTF-8 bytes strictly (invalid UTF-8 or a BOM is a parse error).
        public static JValue ParseUtf8(byte[] data, int offset, int count, int maxDepth)
        {
            string s;
            try { s = StrictUtf8.GetString(data, offset, count); }
            catch (ArgumentException) { throw new JsonException("invalid UTF-8"); }
            return Parse(s, maxDepth);
        }

        public static JValue Parse(string text) { return Parse(text, DefaultMaxDepth); }

        public static JValue Parse(string text, int maxDepth)
        {
            if (text == null) throw new JsonException("null input");
            Reader r = new Reader(text, maxDepth);
            r.SkipWs();
            JValue v = r.ParseValue(0);
            r.SkipWs();
            if (r.Pos != text.Length) throw r.Err("trailing data");
            return v;
        }

        sealed class Reader
        {
            readonly string s;
            readonly int maxDepth;
            public int Pos;

            public Reader(string text, int depth) { s = text; maxDepth = depth; Pos = 0; }

            public JsonException Err(string what)
            {
                return new JsonException(what + " at offset " + Pos.ToString(CultureInfo.InvariantCulture));
            }

            public void SkipWs()
            {
                while (Pos < s.Length)
                {
                    char c = s[Pos];
                    if (c == ' ' || c == '\t' || c == '\n' || c == '\r') Pos++;
                    else break;
                }
            }

            public JValue ParseValue(int depth)
            {
                if (Pos >= s.Length) throw Err("unexpected end");
                char c = s[Pos];
                switch (c)
                {
                    case '{': return ParseObject(depth + 1);
                    case '[': return ParseArray(depth + 1);
                    case '"': return JValue.From(ParseString());
                    case 't': Literal("true"); return JValue.From(true);
                    case 'f': Literal("false"); return JValue.From(false);
                    case 'n': Literal("null"); return JValue.Null();
                    default:
                        if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber();
                        throw Err("unexpected character");
                }
            }

            void Literal(string word)
            {
                if (Pos + word.Length > s.Length || string.CompareOrdinal(s, Pos, word, 0, word.Length) != 0)
                    throw Err("bad literal");
                Pos += word.Length;
            }

            JValue ParseObject(int depth)
            {
                if (depth > maxDepth) throw Err("nesting too deep");
                Pos++; // '{'
                JValue o = JValue.NewObject();
                SkipWs();
                if (Pos < s.Length && s[Pos] == '}') { Pos++; return o; }
                while (true)
                {
                    SkipWs();
                    if (Pos >= s.Length || s[Pos] != '"') throw Err("expected member name");
                    string key = ParseString();
                    SkipWs();
                    if (Pos >= s.Length || s[Pos] != ':') throw Err("expected ':'");
                    Pos++;
                    SkipWs();
                    JValue v = ParseValue(depth);
                    if (!o.AddMemberUnique(key, v)) throw Err("duplicate member name");
                    SkipWs();
                    if (Pos >= s.Length) throw Err("unexpected end in object");
                    char c = s[Pos++];
                    if (c == ',') continue;
                    if (c == '}') return o;
                    Pos--;
                    throw Err("expected ',' or '}'");
                }
            }

            JValue ParseArray(int depth)
            {
                if (depth > maxDepth) throw Err("nesting too deep");
                Pos++; // '['
                JValue a = JValue.NewArray();
                SkipWs();
                if (Pos < s.Length && s[Pos] == ']') { Pos++; return a; }
                while (true)
                {
                    SkipWs();
                    a.Add(ParseValue(depth));
                    SkipWs();
                    if (Pos >= s.Length) throw Err("unexpected end in array");
                    char c = s[Pos++];
                    if (c == ',') continue;
                    if (c == ']') return a;
                    Pos--;
                    throw Err("expected ',' or ']'");
                }
            }

            string ParseString()
            {
                Pos++; // opening quote
                StringBuilder sb = null;
                int runStart = Pos;
                while (true)
                {
                    if (Pos >= s.Length) throw Err("unterminated string");
                    char c = s[Pos];
                    if (c == '"')
                    {
                        string tail = s.Substring(runStart, Pos - runStart);
                        Pos++;
                        if (sb == null) return tail;
                        sb.Append(tail);
                        return sb.ToString();
                    }
                    if (c < 0x20) throw Err("control character in string");
                    if (c >= 0xD800 && c <= 0xDFFF) // raw UTF-16 surrogates must pair up too (strict UTF-8 input never has lone ones)
                    {
                        if (c > 0xDBFF || Pos + 1 >= s.Length || s[Pos + 1] < 0xDC00 || s[Pos + 1] > 0xDFFF) throw Err("lone surrogate");
                        Pos += 2;
                        continue;
                    }
                    if (c != '\\') { Pos++; continue; }
                    if (sb == null) sb = new StringBuilder();
                    sb.Append(s, runStart, Pos - runStart);
                    Pos++;
                    if (Pos >= s.Length) throw Err("unterminated escape");
                    char e = s[Pos++];
                    switch (e)
                    {
                        case '"': sb.Append('"'); break;
                        case '\\': sb.Append('\\'); break;
                        case '/': sb.Append('/'); break;
                        case 'b': sb.Append('\b'); break;
                        case 'f': sb.Append('\f'); break;
                        case 'n': sb.Append('\n'); break;
                        case 'r': sb.Append('\r'); break;
                        case 't': sb.Append('\t'); break;
                        case 'u':
                            {
                                if (Pos + 4 > s.Length) throw Err("short \\u escape");
                                int cp = 0;
                                for (int k = 0; k < 4; k++)
                                {
                                    int h = HexVal(s[Pos + k]);
                                    if (h < 0) throw Err("bad \\u escape");
                                    cp = (cp << 4) | h;
                                }
                                Pos += 4;
                                // review 2026-11-10: same rule as the proxy's reader (no parser differential): a high
                                // surrogate must be followed by a \u low surrogate escape; a lone one is an error.
                                if (cp >= 0xD800 && cp <= 0xDBFF)
                                {
                                    if (Pos + 6 > s.Length || s[Pos] != '\\' || s[Pos + 1] != 'u') throw Err("lone surrogate");
                                    int lo = 0;
                                    for (int k = 0; k < 4; k++)
                                    {
                                        int h = HexVal(s[Pos + 2 + k]);
                                        if (h < 0) throw Err("bad \\u escape");
                                        lo = (lo << 4) | h;
                                    }
                                    if (lo < 0xDC00 || lo > 0xDFFF) throw Err("lone surrogate");
                                    Pos += 6;
                                    sb.Append((char)cp);
                                    sb.Append((char)lo);
                                }
                                else if (cp >= 0xDC00 && cp <= 0xDFFF) throw Err("lone surrogate");
                                else sb.Append((char)cp);
                                break;
                            }
                        default: Pos--; throw Err("bad escape");
                    }
                    runStart = Pos;
                }
            }

            static int HexVal(char c)
            {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            }

            JValue ParseNumber()
            {
                int start = Pos;
                if (s[Pos] == '-') Pos++;
                if (Pos >= s.Length) throw Err("bad number");
                if (s[Pos] == '0') Pos++;
                else if (s[Pos] >= '1' && s[Pos] <= '9') { while (Pos < s.Length && s[Pos] >= '0' && s[Pos] <= '9') Pos++; }
                else throw Err("bad number");
                if (Pos < s.Length && s[Pos] == '.')
                {
                    Pos++;
                    int d0 = Pos;
                    while (Pos < s.Length && s[Pos] >= '0' && s[Pos] <= '9') Pos++;
                    if (Pos == d0) throw Err("bad fraction");
                }
                if (Pos < s.Length && (s[Pos] == 'e' || s[Pos] == 'E'))
                {
                    Pos++;
                    if (Pos < s.Length && (s[Pos] == '+' || s[Pos] == '-')) Pos++;
                    int d0 = Pos;
                    while (Pos < s.Length && s[Pos] >= '0' && s[Pos] <= '9') Pos++;
                    if (Pos == d0) throw Err("bad exponent");
                }
                if (Pos - start > 64) throw Err("number too long");
                string raw = s.Substring(start, Pos - start);
                double d;
                if (!double.TryParse(raw, NumberStyles.Float, CultureInfo.InvariantCulture, out d) || double.IsInfinity(d))
                    throw Err("number out of range");
                return JValue.RawNumber(raw);
            }
        }
    }

    public static class JsonWriter
    {
        // ASCII-only output: every non-ASCII or control character is written as \uXXXX.
        public static string Write(JValue v)
        {
            StringBuilder sb = new StringBuilder(256);
            Write(v, sb);
            return sb.ToString();
        }

        public static void Write(JValue v, StringBuilder sb)
        {
            if (v == null) { sb.Append("null"); return; }
            switch (v.Type)
            {
                case JType.Null: sb.Append("null"); break;
                case JType.Bool: sb.Append(v.BoolValue ? "true" : "false"); break;
                case JType.Number: sb.Append(v.Text); break;
                case JType.String: WriteString(v.Text, sb); break;
                case JType.Array:
                    sb.Append('[');
                    for (int i = 0; i < v.Items.Count; i++)
                    {
                        if (i > 0) sb.Append(',');
                        Write(v.Items[i], sb);
                    }
                    sb.Append(']');
                    break;
                default:
                    sb.Append('{');
                    for (int i = 0; i < v.Members.Count; i++)
                    {
                        if (i > 0) sb.Append(',');
                        WriteString(v.Members[i].Key, sb);
                        sb.Append(':');
                        Write(v.Members[i].Value, sb);
                    }
                    sb.Append('}');
                    break;
            }
        }

        // "Compact JSON, one top-level key per line" (the MCP text form of a pipe result).
        public static string WriteTopLines(JValue v)
        {
            if (v == null || v.Type != JType.Object || v.Members.Count == 0) return Write(v);
            StringBuilder sb = new StringBuilder(512);
            sb.Append("{\n");
            for (int i = 0; i < v.Members.Count; i++)
            {
                WriteString(v.Members[i].Key, sb);
                sb.Append(':');
                Write(v.Members[i].Value, sb);
                sb.Append(i + 1 < v.Members.Count ? ",\n" : "\n");
            }
            sb.Append('}');
            return sb.ToString();
        }

        public static string Quote(string s)
        {
            StringBuilder sb = new StringBuilder(s == null ? 4 : s.Length + 2);
            WriteString(s, sb);
            return sb.ToString();
        }

        public static void WriteString(string s, StringBuilder sb)
        {
            if (s == null) { sb.Append("null"); return; }
            sb.Append('"');
            for (int i = 0; i < s.Length; i++)
            {
                char c = s[i];
                switch (c)
                {
                    case '"': sb.Append("\\\""); break;
                    case '\\': sb.Append("\\\\"); break;
                    case '\n': sb.Append("\\n"); break;
                    case '\r': sb.Append("\\r"); break;
                    case '\t': sb.Append("\\t"); break;
                    case '\b': sb.Append("\\b"); break;
                    case '\f': sb.Append("\\f"); break;
                    default:
                        if (c < 0x20 || c > 0x7E)
                        {
                            sb.Append("\\u");
                            sb.Append(((int)c).ToString("x4", CultureInfo.InvariantCulture));
                        }
                        else sb.Append(c);
                        break;
                }
            }
            sb.Append('"');
        }
    }
}
