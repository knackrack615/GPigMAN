// SPDX-License-Identifier: AGPL-3.0-or-later
// GPigMAN, Copyright (C) 2026 Knackrack615 (https://github.com/knackrack615)
// Licensed under the GNU AGPL v3 or later, with an author-attribution term: see LICENSE and NOTICE.
// GPigMAN MCP bridge: small JSON-Schema (draft 2020-12 subset) validator for tool arguments.
// Supported: type (string or list), properties, required, additionalProperties (false or schema), enum, const,
// minimum/maximum/exclusiveMinimum/exclusiveMaximum, minLength/maxLength, items, minItems/maxItems,
// anyOf/oneOf (accepted when any branch validates), allOf. Unknown keywords (description, default, pattern,
// format, examples, ...) are ignored: the proxy re-validates every parameter with its own typed getters.
using System;
using System.Collections.Generic;
using System.Globalization;

namespace GpigMcp
{
    public static class SchemaCheck
    {
        const int MaxDepth = 32;
        const int MaxErrors = 8;

        // Returns null when valid, else a short multi-line error text ("/path: problem").
        public static string Validate(JValue schema, JValue value)
        {
            List<string> errs = new List<string>();
            Check(schema, value, "", errs, 0);
            if (errs.Count == 0) return null;
            return string.Join("\n", errs.ToArray());
        }

        static void Add(List<string> errs, string path, string what)
        {
            if (errs.Count < MaxErrors) errs.Add((path.Length == 0 ? "/" : path) + ": " + what);
        }

        static bool Check(JValue schema, JValue v, string path, List<string> errs, int depth)
        {
            if (schema == null) return true;
            if (schema.IsBool) { if (!schema.BoolValue) { Add(errs, path, "not allowed"); return false; } return true; }
            if (!schema.IsObject) return true;
            if (depth > MaxDepth) { Add(errs, path, "schema too deep"); return false; }
            int before = errs.Count;

            JValue t = schema.Get("type");
            if (t != null)
            {
                bool ok = false;
                string want = "";
                if (t.IsString) { ok = TypeMatches(t.Text, v); want = t.Text; }
                else if (t.IsArray)
                {
                    List<string> names = new List<string>();
                    foreach (JValue tn in t.Items)
                    {
                        if (!tn.IsString) continue;
                        names.Add(tn.Text);
                        if (TypeMatches(tn.Text, v)) ok = true;
                    }
                    want = string.Join("|", names.ToArray());
                }
                else ok = true;
                if (!ok) { Add(errs, path, "expected " + want + ", got " + TypeName(v)); return false; }
            }

            JValue en = schema.Get("enum");
            if (en != null && en.IsArray)
            {
                bool hit = false;
                foreach (JValue e in en.Items) if (JValue.DeepEquals(e, v)) { hit = true; break; }
                if (!hit) Add(errs, path, "must be one of " + Short(en.ToJson(), 200));
            }
            JValue cn = schema.Get("const");
            if (cn != null && !JValue.DeepEquals(cn, v)) Add(errs, path, "must be " + Short(cn.ToJson(), 100));

            if (v.IsNumber)
            {
                double d;
                if (v.TryGetDouble(out d))
                {
                    double lim;
                    if (Num(schema, "minimum", out lim) && d < lim) Add(errs, path, "must be >= " + Fmt(lim));
                    if (Num(schema, "maximum", out lim) && d > lim) Add(errs, path, "must be <= " + Fmt(lim));
                    if (Num(schema, "exclusiveMinimum", out lim) && d <= lim) Add(errs, path, "must be > " + Fmt(lim));
                    if (Num(schema, "exclusiveMaximum", out lim) && d >= lim) Add(errs, path, "must be < " + Fmt(lim));
                }
            }
            else if (v.IsString)
            {
                double lim;
                if (Num(schema, "minLength", out lim) && v.Text.Length < lim) Add(errs, path, "shorter than " + Fmt(lim));
                if (Num(schema, "maxLength", out lim) && v.Text.Length > lim) Add(errs, path, "longer than " + Fmt(lim));
            }
            else if (v.IsArray)
            {
                double lim;
                if (Num(schema, "minItems", out lim) && v.Items.Count < lim) Add(errs, path, "fewer than " + Fmt(lim) + " items");
                if (Num(schema, "maxItems", out lim) && v.Items.Count > lim) Add(errs, path, "more than " + Fmt(lim) + " items");
                JValue items = schema.Get("items");
                if (items != null && (items.IsObject || items.IsBool))
                    for (int i = 0; i < v.Items.Count && errs.Count < MaxErrors; i++)
                        Check(items, v.Items[i], path + "/" + i.ToString(CultureInfo.InvariantCulture), errs, depth + 1);
            }
            else if (v.IsObject)
            {
                JValue props = schema.Get("properties");
                JValue req = schema.Get("required");
                if (req != null && req.IsArray)
                    foreach (JValue r in req.Items)
                        if (r.IsString && !v.Has(r.Text)) Add(errs, path + "/" + r.Text, "required");
                JValue addl = schema.Get("additionalProperties");
                foreach (KeyValuePair<string, JValue> m in v.Members)
                {
                    if (errs.Count >= MaxErrors) break;
                    JValue ps = (props != null && props.IsObject) ? props.Get(m.Key) : null;
                    string sub = path + "/" + m.Key;
                    if (ps != null) Check(ps, m.Value, sub, errs, depth + 1);
                    else if (addl != null)
                    {
                        if (addl.IsBool && !addl.BoolValue) Add(errs, sub, "unknown parameter");
                        else if (addl.IsObject) Check(addl, m.Value, sub, errs, depth + 1);
                    }
                }
            }

            JValue all = schema.Get("allOf");
            if (all != null && all.IsArray)
                foreach (JValue br in all.Items) Check(br, v, path, errs, depth + 1);
            JValue any = schema.Get("anyOf") ?? schema.Get("oneOf");
            if (any != null && any.IsArray && any.Items.Count > 0)
            {
                bool okAny = false;
                string firstErr = null;
                foreach (JValue br in any.Items)
                {
                    List<string> tmp = new List<string>();
                    Check(br, v, path, tmp, depth + 1);
                    if (tmp.Count == 0) { okAny = true; break; }
                    if (firstErr == null) firstErr = tmp[0];
                }
                if (!okAny) Add(errs, path, "matches no allowed form" + (firstErr != null ? " (" + firstErr + ")" : ""));
            }
            return errs.Count == before;
        }

        static bool TypeMatches(string t, JValue v)
        {
            switch (t)
            {
                case "object": return v.IsObject;
                case "array": return v.IsArray;
                case "string": return v.IsString;
                case "boolean": return v.IsBool;
                case "null": return v.IsNull;
                case "number": return v.IsNumber;
                case "integer": return v.IsNumber && v.IsIntegral;
                default: return true;
            }
        }

        static string TypeName(JValue v)
        {
            switch (v.Type)
            {
                case JType.Object: return "object";
                case JType.Array: return "array";
                case JType.String: return "string";
                case JType.Bool: return "boolean";
                case JType.Null: return "null";
                default: return v.IsIntegral ? "integer" : "number";
            }
        }

        static bool Num(JValue schema, string key, out double d)
        {
            d = 0;
            JValue n = schema.Get(key);
            return n != null && n.TryGetDouble(out d);
        }

        static string Fmt(double d) { return d.ToString("R", CultureInfo.InvariantCulture); }

        static string Short(string s, int max) { return s.Length <= max ? s : s.Substring(0, max) + "..."; }

        // Top-level property names of an object schema (null when the schema has no "properties").
        public static List<string> PropertyNames(JValue schema)
        {
            if (schema == null || !schema.IsObject) return null;
            JValue p = schema.Get("properties");
            if (p == null || !p.IsObject) return null;
            List<string> l = new List<string>();
            foreach (KeyValuePair<string, JValue> m in p.Members) l.Add(m.Key);
            return l;
        }
    }
}
