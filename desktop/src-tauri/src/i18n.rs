//! Shared single-source localization dictionary loaded from `desktop/renderer/i18n-strings.json`.

use std::collections::BTreeMap;
use std::sync::OnceLock;

/// Raw JSON translation table shared with the renderer and Electron main process.
const STRINGS_JSON: &str = include_str!("../../renderer/i18n-strings.json");

type MessageTable = BTreeMap<String, [String; 2]>;

fn table() -> &'static MessageTable {
    static TABLE: OnceLock<MessageTable> = OnceLock::new();
    TABLE.get_or_init(|| {
        serde_json::from_str(STRINGS_JSON)
            .expect("desktop/renderer/i18n-strings.json must be a valid map of key -> [en, zh-CN]")
    })
}

/// Normalizes a locale string to the supported set (`"zh-CN"` or `"en"`).
pub fn normalize_language(language: &str) -> &'static str {
    if language == "zh-CN" {
        "zh-CN"
    } else {
        "en"
    }
}

/// Returns the number of translation keys embedded from `i18n-strings.json`.
pub fn message_count() -> usize {
    table().len()
}

/// Looks up a localized string without placeholder substitution.
pub fn translate<'a>(language: &str, key: &'a str) -> &'a str {
    let index = usize::from(normalize_language(language) == "zh-CN");
    table()
        .get(key)
        .map(|pair| pair[index].as_str())
        .unwrap_or(key)
}

/// Looks up a localized string and replaces `{name}` placeholders using `values`.
pub fn translate_with(language: &str, key: &str, values: &[(&str, &str)]) -> String {
    let template = translate(language, key);
    if values.is_empty() || !template.contains('{') {
        return template.to_owned();
    }
    let mut output = String::with_capacity(template.len());
    let mut rest = template;
    while let Some(open) = rest.find('{') {
        output.push_str(&rest[..open]);
        let after_open = &rest[open + 1..];
        let Some(close) = after_open.find('}') else {
            output.push_str(&rest[open..]);
            return output;
        };
        let placeholder = &after_open[..close];
        if let Some((_, replacement)) = values.iter().find(|(name, _)| *name == placeholder) {
            output.push_str(replacement);
        } else {
            output.push('{');
            output.push_str(placeholder);
            output.push('}');
        }
        rest = &after_open[close + 1..];
    }
    output.push_str(rest);
    output
}

/// Formatted source metadata for an incoming pairing request.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct PairingSourceLabel {
    pub kind: String,
    pub label: String,
    pub show_address: bool,
}

/// Maps an overlay provider identifier to its display name (matches `desktop/renderer/i18n.js`).
pub fn provider_display_name(provider_id: &str) -> &'static str {
    match provider_id.trim().to_ascii_lowercase().as_str() {
        "tailscale" => "Tailscale",
        "easytier" => "EasyTier",
        "headscale" => "Headscale",
        "zerotier" => "ZeroTier",
        "direct_ipv6" => "Direct IPv6",
        _ => "",
    }
}

/// Returns `true` when `address` represents a loopback host address.
pub fn is_loopback_address(address: &str) -> bool {
    let trimmed = address.trim().to_ascii_lowercase();
    let value = trimmed
        .strip_prefix('[')
        .and_then(|s| s.strip_suffix(']'))
        .unwrap_or(&trimmed);
    if value.is_empty() {
        return false;
    }
    if matches!(value, "localhost" | "::1" | "0:0:0:0:0:0:0:1") {
        return true;
    }
    let ipv4 = value.strip_prefix("::ffff:").unwrap_or(value);
    let mut parts = ipv4.split('.');
    let mut count = 0;
    let first = parts.next();
    if first != Some("127") {
        return false;
    }
    for part in parts {
        count += 1;
        if part.is_empty() || part.len() > 3 || !part.bytes().all(|b| b.is_ascii_digit()) {
            return false;
        }
    }
    count == 3
}

/// Formats the localized origin badge/text for a pairing request (`desktop/renderer/i18n.js`).
pub fn format_pairing_source(pairing: &serde_json::Value, language: &str) -> PairingSourceLabel {
    if pairing
        .get("viaOverlay")
        .and_then(serde_json::Value::as_bool)
        == Some(true)
    {
        let provider_id = pairing
            .get("overlayProvider")
            .and_then(serde_json::Value::as_str)
            .unwrap_or("")
            .trim()
            .to_ascii_lowercase();
        let display_name = provider_display_name(&provider_id);
        if !display_name.is_empty() {
            let label = if provider_id == "tailscale" {
                translate(language, "pairingSourceTailscale").to_owned()
            } else {
                translate_with(language, "pairingSourceProvider", &[("provider", display_name)])
            };
            return PairingSourceLabel {
                kind: provider_id,
                label,
                show_address: false,
            };
        }
        return PairingSourceLabel {
            kind: "overlay".to_owned(),
            label: translate(language, "pairingSourceOverlay").to_owned(),
            show_address: false,
        };
    }
    let address = pairing
        .get("address")
        .and_then(serde_json::Value::as_str)
        .unwrap_or("")
        .trim();
    if !address.is_empty() && !is_loopback_address(address) {
        return PairingSourceLabel {
            kind: "lan".to_owned(),
            label: translate_with(language, "pairingSourceLan", &[("address", address)]),
            show_address: true,
        };
    }
    PairingSourceLabel {
        kind: "lan".to_owned(),
        label: translate(language, "pairingSourceLocal").to_owned(),
        show_address: false,
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    #[test]
    fn embeds_non_empty_shared_dictionary() {
        assert!(message_count() >= 500, "expected full i18n dictionary, got {}", message_count());
        assert_eq!(normalize_language("zh-CN"), "zh-CN");
        assert_eq!(normalize_language("en"), "en");
        assert_eq!(normalize_language("fr-FR"), "en");
    }

    #[test]
    fn translates_known_keys_and_falls_back_on_unknown() {
        assert_eq!(translate("en", "trayOpen"), "Open SideLantern");
        assert_eq!(translate("zh-CN", "trayOpen"), "打开 SideLantern");
        assert_eq!(translate("en", "__missing_key__"), "__missing_key__");
    }

    #[test]
    fn substitutes_named_placeholders_and_preserves_unknown_ones() {
        let en = translate_with("en", "updateBannerTitle", &[("version", "0.1.0")]);
        let zh = translate_with("zh-CN", "updateBannerTitle", &[("version", "0.1.0")]);
        assert!(en.contains("0.1.0"), "unexpected EN output: {en}");
        assert!(zh.contains("0.1.0"), "unexpected zh-CN output: {zh}");

        let preserved = translate_with("en", "updateBannerTitle", &[("other", "x")]);
        assert!(preserved.contains("{version}"), "unknown placeholder should stay intact: {preserved}");
    }

    #[test]
    fn formats_pairing_sources_matching_renderer_i18n() {
        let ts = format_pairing_source(
            &json!({ "viaOverlay": true, "overlayProvider": "tailscale" }),
            "en",
        );
        assert_eq!(ts.kind, "tailscale");
        assert_eq!(ts.label, "Tailscale Remote");
        assert!(!ts.show_address);

        let et = format_pairing_source(
            &json!({ "viaOverlay": true, "overlayProvider": "easytier" }),
            "zh-CN",
        );
        assert_eq!(et.kind, "easytier");
        assert_eq!(et.label, "EasyTier 远程");

        let lan = format_pairing_source(&json!({ "address": "192.168.1.42" }), "en");
        assert_eq!(lan.kind, "lan");
        assert_eq!(lan.label, "LAN · 192.168.1.42");
        assert!(lan.show_address);

        let loopback = format_pairing_source(&json!({ "address": "127.0.0.1" }), "zh-CN");
        assert_eq!(loopback.label, "本地网络");
        assert!(!loopback.show_address);
        assert!(is_loopback_address("[::1]"));
        assert!(is_loopback_address("::ffff:127.0.0.1"));
        assert!(!is_loopback_address("192.168.1.1"));
    }
}
