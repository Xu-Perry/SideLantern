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

#[cfg(test)]
mod tests {
    use super::*;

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
}
