using System;
using System.Collections.Generic;
using System.Globalization;
using System.Text;

namespace SideLantern.HostService
{
    internal static class HostProtocol
    {
        internal const string ControlPipeName = @"\\.\pipe\SideLantern.Control.v1";
        internal const int MaxCommandLineBytes = 256 * 1024;
        internal const int DefaultHostPort = 47989;
        internal const int DefaultTsnetPort = 41642;
        internal const int DefaultEasyTierPort = 11012;
        internal const string TailscaleSuffix = "-sl-server";

        internal static bool IsValidHostPort(int port)
        {
            return port >= 1029 && port <= 65514 && port != 47959 && port != 47980 && port != 47985;
        }

        internal static bool IsValidListenPort(int port)
        {
            return port == 0 || (port >= 1024 && port <= 65535);
        }

        internal static bool TryPort(string command, out int port)
        {
            port = 0;
            return command != null && command.StartsWith("OPEN ", StringComparison.Ordinal)
                && Int32.TryParse(command.Substring(5), NumberStyles.None, CultureInfo.InvariantCulture, out port)
                && port >= 1029 && port <= 65514;
        }

        internal static bool IsValidUsername(string value)
        {
            if (String.IsNullOrEmpty(value) || value.Length > 64)
                return false;
            for (int i = 0; i < value.Length; i++)
            {
                char c = value[i];
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.'))
                    return false;
            }
            return true;
        }

        internal static bool IsValidHex(string value, int exactLength)
        {
            if (value == null || value.Length != exactLength)
                return false;
            for (int i = 0; i < value.Length; i++)
            {
                char c = value[i];
                bool isHex = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
                if (!isHex)
                    return false;
            }
            return true;
        }

        internal static bool IsValidNetworkField(string value, int maxLength)
        {
            if (String.IsNullOrWhiteSpace(value))
                return false;
            string trimmed = value.Trim();
            if (trimmed.Length == 0 || trimmed.Length > maxLength)
                return false;
            for (int i = 0; i < trimmed.Length; i++)
            {
                if (trimmed[i] < 0x20 || trimmed[i] == 0x7f)
                    return false;
            }
            return true;
        }

        internal static bool IsValidPeerUrl(string rawUrl)
        {
            if (String.IsNullOrWhiteSpace(rawUrl))
                return false;
            string trimmed = rawUrl.Trim();
            for (int i = 0; i < trimmed.Length; i++)
            {
                if (trimmed[i] < 0x20 || trimmed[i] == 0x7f || Char.IsWhiteSpace(trimmed[i]))
                    return false;
            }
            Uri parsed;
            if (!Uri.TryCreate(trimmed, UriKind.Absolute, out parsed))
                return false;
            string scheme = parsed.Scheme.ToLowerInvariant();
            if (scheme != "tcp" && scheme != "udp")
                return false;
            if (String.IsNullOrEmpty(parsed.Host) || parsed.IsDefaultPort || parsed.Port <= 0 || parsed.Port > 65535)
                return false;
            return true;
        }

        internal static bool IsValidIpAddress(string raw)
        {
            return DataMigration.IsValidStrictIpAddress(raw);
        }

        internal static string EncodeEasyTierInvite(string networkName, string networkSecret, IList<string> peers)
        {
            if (!IsValidNetworkField(networkName, 64) || !IsValidNetworkField(networkSecret, 128))
                throw new ArgumentException("EasyTier credentials are missing or invalid.");
            var validPeers = new List<string>();
            if (peers != null)
            {
                for (int i = 0; i < peers.Count; i++)
                {
                    if (IsValidPeerUrl(peers[i]))
                        validPeers.Add(peers[i].Trim());
                }
            }
            if (validPeers.Count == 0)
                throw new ArgumentException("At least one valid EasyTier peer URL is required.");
            var payload = new Dictionary<string, object>(StringComparer.Ordinal);
            payload["n"] = networkName.Trim();
            payload["s"] = networkSecret.Trim();
            payload["p"] = validPeers;
            string json = SimpleJson.Serialize(payload);
            string b64 = Convert.ToBase64String(Encoding.UTF8.GetBytes(json))
                .Replace('+', '-').Replace('/', '_').TrimEnd('=');
            return "sl-et://v1/" + b64;
        }

        internal static string FormatHostLabel(string raw)
        {
            string value = raw == null ? "" : raw.Trim().TrimEnd('.');
            if (value.Length >= 6 && value.EndsWith(".local", StringComparison.OrdinalIgnoreCase))
                value = value.Substring(0, value.Length - 6);
            if (value.Length == 0)
                value = "SideLantern";
            if (value.EndsWith(TailscaleSuffix, StringComparison.OrdinalIgnoreCase))
                return value.Length > 63 ? value.Substring(0, 63) : value;
            int maxPrefix = 63 - TailscaleSuffix.Length;
            string prefix = value.Length > maxPrefix ? value.Substring(0, maxPrefix) : value;
            prefix = prefix.TrimEnd('-');
            if (prefix.Length == 0)
                prefix = "SideLantern";
            return prefix + TailscaleSuffix;
        }

        internal static string FormatTcpPorts(int port)
        {
            return String.Format(CultureInfo.InvariantCulture, "{0},{1},{2}", port - 5, port, port + 21);
        }

        internal static string FormatUdpPorts(int port)
        {
            return String.Format(CultureInfo.InvariantCulture, "{0}-{1},{2}", port + 9, port + 11, port + 13);
        }

        internal static string RedactSecrets(string line)
        {
            if (String.IsNullOrEmpty(line))
                return "";
            string result = line;
            // Redact PEM private key blocks (advance past non-key headers like CERTIFICATE).
            int searchFrom = 0;
            while (searchFrom < result.Length)
            {
                int pemStart = result.IndexOf("-----BEGIN ", searchFrom, StringComparison.OrdinalIgnoreCase);
                if (pemStart < 0)
                    break;
                int headerEnd = result.IndexOf("-----", pemStart + 11, StringComparison.Ordinal);
                if (headerEnd < 0)
                    break;
                int keyMarker = result.IndexOf("PRIVATE KEY-----", pemStart, headerEnd + 5 - pemStart, StringComparison.OrdinalIgnoreCase);
                if (keyMarker < 0)
                {
                    searchFrom = headerEnd + 5;
                    continue;
                }
                int endIdx = result.IndexOf("-----END ", keyMarker, StringComparison.OrdinalIgnoreCase);
                if (endIdx < 0)
                {
                    result = result.Substring(0, pemStart) + "[REDACTED_PEM_KEY]";
                    break;
                }
                int closeDashes = result.IndexOf("-----", endIdx + 9, StringComparison.Ordinal);
                int stopAt = closeDashes >= 0 ? closeDashes + 5 : result.Length;
                result = result.Substring(0, pemStart) + "[REDACTED_PEM_KEY]" + result.Substring(stopAt);
                searchFrom = pemStart + "[REDACTED_PEM_KEY]".Length;
            }

            // Redact EasyTier invite tokens.
            result = System.Text.RegularExpressions.Regex.Replace(
                result,
                @"sl-et://v1/[A-Za-z0-9\-_]+",
                "sl-et://v1/[REDACTED]");

            // Redact all occurrences of secret JSON string keys (handling escaped quotes).
            result = System.Text.RegularExpressions.Regex.Replace(
                result,
                "(\"(?:riKeyHex|networkSecret|network_secret|passwordHash|password)\"\\s*:\\s*\")(?:\\\\.|[^\"\\\\])*(\")",
                "$1[REDACTED]$2",
                System.Text.RegularExpressions.RegexOptions.IgnoreCase);

            // Redact query/header secrets: rikey=..., pin=..., Authorization: ...
            result = System.Text.RegularExpressions.Regex.Replace(
                result,
                @"((?:rikey|pin)\s*=\s*)[^\s&;""']+",
                "$1[REDACTED]",
                System.Text.RegularExpressions.RegexOptions.IgnoreCase);
            result = System.Text.RegularExpressions.Regex.Replace(
                result,
                @"(Authorization\s*:\s*)[^\r\n""]+",
                "$1[REDACTED]",
                System.Text.RegularExpressions.RegexOptions.IgnoreCase);

            return result;
        }

        internal static string BuildResponse(string id, bool ok, object result, string errorCode, string errorMessage)
        {
            var payload = new Dictionary<string, object>(StringComparer.Ordinal);
            payload["id"] = id ?? "";
            payload["ok"] = ok;
            if (ok)
            {
                payload["result"] = result;
            }
            else
            {
                var err = new Dictionary<string, object>(StringComparer.Ordinal);
                err["code"] = errorCode ?? "INTERNAL";
                err["message"] = errorMessage ?? "Operation failed.";
                payload["error"] = err;
            }
            return SimpleJson.Serialize(payload);
        }

        internal static string BuildEvent(string eventName, object data)
        {
            var payload = new Dictionary<string, object>(StringComparer.Ordinal);
            payload["event"] = eventName;
            payload["data"] = data;
            return SimpleJson.Serialize(payload);
        }

        internal static string Quote(string value)
        {
            var result = new StringBuilder("\"");
            int escapes = 0;
            foreach (char character in value)
            {
                if (character == '\\')
                {
                    escapes++;
                    continue;
                }
                if (character == '"') result.Append('\\', escapes + 1);
                result.Append('\\', escapes).Append(character);
                escapes = 0;
            }
            return result.Append('\\', escapes * 2).Append('"').ToString();
        }
    }
}
