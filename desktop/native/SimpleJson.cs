using System;
using System.Collections;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

internal static class SimpleJson
{
    private const int MaxDepth = 32;
    private const int DefaultMaxInputLength = 8 * 1024 * 1024;

    internal static object Parse(string json)
    {
        return Parse(json, DefaultMaxInputLength);
    }

    internal static object Parse(string json, int maxLength)
    {
        if (json == null)
            throw new FormatException("JSON input is null.");
        if (maxLength <= 0 || json.Length > maxLength)
            throw new FormatException("JSON input exceeds maximum allowed size.");
        var parser = new Parser(json);
        object value = parser.ParseValue(0);
        parser.SkipWhitespace();
        if (!parser.End)
            throw new FormatException("Unexpected trailing characters in JSON.");
        return value;
    }

    internal static Dictionary<string, object> ParseObject(string json)
    {
        return ParseObject(json, DefaultMaxInputLength);
    }

    internal static Dictionary<string, object> ParseObject(string json, int maxLength)
    {
        var obj = Parse(json, maxLength) as Dictionary<string, object>;
        if (obj == null)
            throw new FormatException("Expected a JSON object.");
        return obj;
    }

    internal static string Serialize(object value)
    {
        var sb = new StringBuilder(128);
        WriteValue(sb, value, 0);
        return sb.ToString();
    }

    internal static string GetString(IDictionary<string, object> obj, string key, string fallback)
    {
        object value;
        if (obj != null && obj.TryGetValue(key, out value) && value is string)
            return (string)value;
        return fallback;
    }

    internal static bool GetBool(IDictionary<string, object> obj, string key, bool fallback)
    {
        object value;
        if (obj != null && obj.TryGetValue(key, out value) && value is bool)
            return (bool)value;
        return fallback;
    }

    internal static bool HasBool(IDictionary<string, object> obj, string key, out bool result)
    {
        object value;
        if (obj != null && obj.TryGetValue(key, out value) && value is bool)
        {
            result = (bool)value;
            return true;
        }
        result = false;
        return false;
    }

    internal static bool HasInt(IDictionary<string, object> obj, string key, out int result)
    {
        object value;
        if (obj != null && obj.TryGetValue(key, out value))
        {
            if (value is long)
            {
                long l = (long)value;
                if (l >= Int32.MinValue && l <= Int32.MaxValue)
                {
                    result = (int)l;
                    return true;
                }
            }
            else if (value is int)
            {
                result = (int)value;
                return true;
            }
            else if (value is double)
            {
                double d = (double)value;
                if (!Double.IsNaN(d) && !Double.IsInfinity(d) && Math.Floor(d) == d && d >= Int32.MinValue && d <= Int32.MaxValue)
                {
                    result = (int)d;
                    return true;
                }
            }
        }
        result = 0;
        return false;
    }

    internal static int GetInt(IDictionary<string, object> obj, string key, int fallback)
    {
        int result;
        return HasInt(obj, key, out result) ? result : fallback;
    }

    internal static IDictionary<string, object> GetObject(IDictionary<string, object> obj, string key)
    {
        object value;
        if (obj != null && obj.TryGetValue(key, out value))
            return value as IDictionary<string, object>;
        return null;
    }

    internal static List<string> GetStringList(IDictionary<string, object> obj, string key)
    {
        var result = new List<string>();
        object value;
        if (obj == null || !obj.TryGetValue(key, out value))
            return result;
        var list = value as IList;
        if (list == null)
            return result;
        foreach (object item in list)
        {
            var s = item as string;
            if (s != null)
                result.Add(s);
        }
        return result;
    }

    private static void WriteValue(StringBuilder sb, object value, int depth)
    {
        if (depth > MaxDepth)
            throw new InvalidOperationException("JSON nesting exceeds maximum depth.");
        if (value == null)
        {
            sb.Append("null");
            return;
        }
        if (value is bool)
        {
            sb.Append(((bool)value) ? "true" : "false");
            return;
        }
        var s = value as string;
        if (s != null)
        {
            WriteString(sb, s);
            return;
        }
        if (value is int)
        {
            sb.Append(((int)value).ToString(CultureInfo.InvariantCulture));
            return;
        }
        if (value is uint)
        {
            sb.Append(((uint)value).ToString(CultureInfo.InvariantCulture));
            return;
        }
        if (value is long)
        {
            sb.Append(((long)value).ToString(CultureInfo.InvariantCulture));
            return;
        }
        if (value is double)
        {
            double d = (double)value;
            if (Double.IsNaN(d) || Double.IsInfinity(d))
                sb.Append("null");
            else
                sb.Append(d.ToString("R", CultureInfo.InvariantCulture));
            return;
        }
        var dict = value as IDictionary<string, object>;
        if (dict != null)
        {
            sb.Append('{');
            bool first = true;
            foreach (KeyValuePair<string, object> kv in dict)
            {
                if (!first) sb.Append(',');
                first = false;
                WriteString(sb, kv.Key);
                sb.Append(':');
                WriteValue(sb, kv.Value, depth + 1);
            }
            sb.Append('}');
            return;
        }
        var rawDict = value as IDictionary;
        if (rawDict != null)
        {
            sb.Append('{');
            bool first = true;
            foreach (DictionaryEntry entry in rawDict)
            {
                if (!first) sb.Append(',');
                first = false;
                WriteString(sb, Convert.ToString(entry.Key, CultureInfo.InvariantCulture));
                sb.Append(':');
                WriteValue(sb, entry.Value, depth + 1);
            }
            sb.Append('}');
            return;
        }
        var enumerable = value as IEnumerable;
        if (enumerable != null)
        {
            sb.Append('[');
            bool first = true;
            foreach (object item in enumerable)
            {
                if (!first) sb.Append(',');
                first = false;
                WriteValue(sb, item, depth + 1);
            }
            sb.Append(']');
            return;
        }
        WriteString(sb, Convert.ToString(value, CultureInfo.InvariantCulture));
    }

    private static void WriteString(StringBuilder sb, string value)
    {
        sb.Append('"');
        for (int i = 0; i < value.Length; i++)
        {
            char c = value[i];
            switch (c)
            {
                case '"': sb.Append("\\\""); break;
                case '\\': sb.Append("\\\\"); break;
                case '\b': sb.Append("\\b"); break;
                case '\f': sb.Append("\\f"); break;
                case '\n': sb.Append("\\n"); break;
                case '\r': sb.Append("\\r"); break;
                case '\t': sb.Append("\\t"); break;
                default:
                    if (c < 0x20)
                        sb.Append("\\u").Append(((int)c).ToString("x4", CultureInfo.InvariantCulture));
                    else
                        sb.Append(c);
                    break;
            }
        }
        sb.Append('"');
    }

    private sealed class Parser
    {
        private readonly string text;
        private int pos;

        internal Parser(string text)
        {
            this.text = text;
        }

        internal bool End
        {
            get { return pos >= text.Length; }
        }

        internal void SkipWhitespace()
        {
            while (pos < text.Length)
            {
                char c = text[pos];
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                    pos++;
                else
                    break;
            }
        }

        internal object ParseValue(int depth)
        {
            if (depth > MaxDepth)
                throw new FormatException("JSON nesting exceeds maximum depth.");
            SkipWhitespace();
            if (pos >= text.Length)
                throw new FormatException("Unexpected end of JSON input.");
            char c = text[pos];
            if (c == '{') return ParseObject(depth + 1);
            if (c == '[') return ParseArray(depth + 1);
            if (c == '"') return ParseString();
            if (c == 't') { ExpectLiteral("true"); return true; }
            if (c == 'f') { ExpectLiteral("false"); return false; }
            if (c == 'n') { ExpectLiteral("null"); return null; }
            if (c == '-' || (c >= '0' && c <= '9')) return ParseNumber();
            throw new FormatException("Unexpected character in JSON.");
        }

        private Dictionary<string, object> ParseObject(int depth)
        {
            pos++; // '{'
            var result = new Dictionary<string, object>(StringComparer.Ordinal);
            SkipWhitespace();
            if (pos < text.Length && text[pos] == '}')
            {
                pos++;
                return result;
            }
            while (true)
            {
                SkipWhitespace();
                if (pos >= text.Length || text[pos] != '"')
                    throw new FormatException("Expected string key in JSON object.");
                string key = ParseString();
                SkipWhitespace();
                if (pos >= text.Length || text[pos] != ':')
                    throw new FormatException("Expected ':' in JSON object.");
                pos++;
                object val = ParseValue(depth);
                result[key] = val;
                SkipWhitespace();
                if (pos >= text.Length)
                    throw new FormatException("Unterminated JSON object.");
                char next = text[pos++];
                if (next == '}') break;
                if (next != ',')
                    throw new FormatException("Expected ',' or '}' in JSON object.");
            }
            return result;
        }

        private List<object> ParseArray(int depth)
        {
            pos++; // '['
            var result = new List<object>();
            SkipWhitespace();
            if (pos < text.Length && text[pos] == ']')
            {
                pos++;
                return result;
            }
            while (true)
            {
                result.Add(ParseValue(depth));
                SkipWhitespace();
                if (pos >= text.Length)
                    throw new FormatException("Unterminated JSON array.");
                char next = text[pos++];
                if (next == ']') break;
                if (next != ',')
                    throw new FormatException("Expected ',' or ']' in JSON array.");
            }
            return result;
        }

        private string ParseString()
        {
            pos++; // '"'
            var sb = new StringBuilder();
            while (pos < text.Length)
            {
                char c = text[pos++];
                if (c == '"')
                    return sb.ToString();
                if (c == '\\')
                {
                    if (pos >= text.Length)
                        throw new FormatException("Unterminated escape sequence.");
                    char esc = text[pos++];
                    switch (esc)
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
                            if (pos + 4 > text.Length)
                                throw new FormatException("Incomplete Unicode escape.");
                            string hex = text.Substring(pos, 4);
                            int code;
                            if (!Int32.TryParse(hex, NumberStyles.AllowHexSpecifier, CultureInfo.InvariantCulture, out code))
                                throw new FormatException("Invalid Unicode escape.");
                            pos += 4;
                            sb.Append((char)code);
                            break;
                        default:
                            throw new FormatException("Invalid escape character.");
                    }
                }
                else
                {
                    if (c < 0x20)
                        throw new FormatException("Unescaped control character in JSON string.");
                    sb.Append(c);
                }
            }
            throw new FormatException("Unterminated JSON string.");
        }

        private object ParseNumber()
        {
            int start = pos;
            bool isFloat = false;
            if (text[pos] == '-') pos++;
            if (pos >= text.Length) throw new FormatException("Invalid JSON number.");
            if (text[pos] == '0')
            {
                pos++;
            }
            else if (text[pos] >= '1' && text[pos] <= '9')
            {
                while (pos < text.Length && text[pos] >= '0' && text[pos] <= '9') pos++;
            }
            else
            {
                throw new FormatException("Invalid JSON number.");
            }
            if (pos < text.Length && text[pos] == '.')
            {
                isFloat = true;
                pos++;
                if (pos >= text.Length || text[pos] < '0' || text[pos] > '9')
                    throw new FormatException("Invalid fractional JSON number.");
                while (pos < text.Length && text[pos] >= '0' && text[pos] <= '9') pos++;
            }
            if (pos < text.Length && (text[pos] == 'e' || text[pos] == 'E'))
            {
                isFloat = true;
                pos++;
                if (pos < text.Length && (text[pos] == '+' || text[pos] == '-')) pos++;
                if (pos >= text.Length || text[pos] < '0' || text[pos] > '9')
                    throw new FormatException("Invalid exponent in JSON number.");
                while (pos < text.Length && text[pos] >= '0' && text[pos] <= '9') pos++;
            }
            string raw = text.Substring(start, pos - start);
            if (!isFloat)
            {
                long intVal;
                if (Int64.TryParse(raw, NumberStyles.AllowLeadingSign, CultureInfo.InvariantCulture, out intVal))
                    return intVal;
            }
            double dblVal;
            if (Double.TryParse(raw, NumberStyles.Float, CultureInfo.InvariantCulture, out dblVal))
                return dblVal;
            throw new FormatException("Invalid JSON number value.");
        }

        private void ExpectLiteral(string literal)
        {
            if (pos + literal.Length > text.Length)
                throw new FormatException("Unexpected end of JSON literal.");
            for (int i = 0; i < literal.Length; i++)
            {
                if (text[pos + i] != literal[i])
                    throw new FormatException("Invalid JSON literal.");
            }
            pos += literal.Length;
        }
    }
}
