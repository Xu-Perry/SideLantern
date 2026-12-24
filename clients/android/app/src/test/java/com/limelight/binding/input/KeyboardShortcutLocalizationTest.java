package com.limelight.binding.input;

import com.limelight.R;

import org.junit.Test;
import org.w3c.dom.Document;
import org.w3c.dom.Element;
import org.w3c.dom.NodeList;

import java.io.File;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import javax.xml.parsers.DocumentBuilderFactory;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;

public class KeyboardShortcutLocalizationTest {

    @Test
    public void shortcutResourcesAreCompleteBilingualAndEnglishHasNoChinese() throws Exception {
        File enFile = resolveAndroidFile("src/main/res/values/strings_sidelantern.xml");
        File zhFile = resolveAndroidFile("src/main/res/values-zh-rCN/strings_sidelantern.xml");
        assertTrue("Missing EN strings_sidelantern.xml at " + enFile.getPath(), enFile.exists());
        assertTrue("Missing zh-rCN strings_sidelantern.xml at " + zhFile.getPath(), zhFile.exists());

        Map<String, String> enStrings = parseStrings(enFile);
        Map<String, String> zhStrings = parseStrings(zhFile);

        Set<String> enShortcutKeys = filterShortcutKeys(enStrings);
        Set<String> zhShortcutKeys = filterShortcutKeys(zhStrings);
        assertTrue("Expected shortcut resources to be present", enShortcutKeys.size() >= 32);
        assertEquals("Shortcut key set mismatch between EN and zh-rCN", enShortcutKeys, zhShortcutKeys);

        Set<String> requiredBuiltInKeys = new HashSet<>(Arrays.asList(
                "sl_shortcut_copy",
                "sl_shortcut_paste",
                "sl_shortcut_cut",
                "sl_shortcut_undo",
                "sl_shortcut_select_all",
                "sl_shortcut_switch_app",
                "sl_shortcut_show_desktop",
                "sl_shortcut_task_manager",
                "sl_shortcut_force_quit",
                "sl_kb_hide",
                "sl_kb_mode_compose",
                "sl_kb_mode_direct",
                "sl_kb_mode_switch_to_direct",
                "sl_kb_mode_switch_to_compose",
                "sl_compose_hint",
                "sl_compose_send",
                "sl_compose_auto_submit",
                "sl_compose_clear"
        ));
        for (String key : requiredBuiltInKeys) {
            assertTrue("Missing requested shortcut key in EN: " + key, enShortcutKeys.contains(key));
            assertTrue("Missing requested shortcut key in zh-rCN: " + key, zhShortcutKeys.contains(key));
        }

        Pattern han = Pattern.compile("[\\u4e00-\\u9fff]");
        for (String key : enShortcutKeys) {
            String enVal = enStrings.get(key);
            String zhVal = zhStrings.get(key);
            assertNotNull("Missing EN value for " + key, enVal);
            assertNotNull("Missing zh-rCN value for " + key, zhVal);
            assertFalse("Empty EN value for " + key, enVal.trim().isEmpty());
            assertFalse("Empty zh-rCN value for " + key, zhVal.trim().isEmpty());
            assertFalse("Residual Chinese in EN shortcut value for " + key + ": " + enVal,
                    han.matcher(enVal).find());
            assertEquals("Placeholder mismatch for " + key,
                    extractPlaceholders(enVal), extractPlaceholders(zhVal));
        }
    }

    @Test
    public void builtInShortcutLabelsFollowLocaleResources() throws Exception {
        Map<Integer, String> enResources = buildResourceMap(parseStrings(
                resolveAndroidFile("src/main/res/values/strings_sidelantern.xml")));
        Map<Integer, String> zhResources = buildResourceMap(parseStrings(
                resolveAndroidFile("src/main/res/values-zh-rCN/strings_sidelantern.xml")));

        final Map<String, String> mem = new HashMap<>();
        KeyboardShortcutStore store = new KeyboardShortcutStore(new KeyboardShortcutStore.Storage() {
            @Override
            public String getString(String key) {
                return mem.get(key);
            }

            @Override
            public void putString(String key, String value) {
                mem.put(key, value);
            }
        });

        KeyboardShortcut.ShortcutLabelProvider enProvider = enResources::get;
        KeyboardShortcut.ShortcutLabelProvider zhProvider = zhResources::get;
        List<KeyboardShortcut> enAll = store.getAllShortcuts(enProvider);
        List<KeyboardShortcut> zhAll = store.getAllShortcuts(zhProvider);
        assertEquals(8, enAll.size());
        assertEquals(8, zhAll.size());

        String[] expectedEn = {
                "Copy", "Paste", "Cut", "Undo", "Select all", "Switch app", "Show desktop", "Task Manager"
        };
        String[] expectedZh = {
                "复制", "粘贴", "剪切", "撤销", "全选", "切换应用", "显示桌面", "任务管理器"
        };
        Pattern han = Pattern.compile("[\\u4e00-\\u9fff]");
        for (int i = 0; i < expectedEn.length; i++) {
            assertEquals(expectedEn[i], enAll.get(i).name);
            assertEquals(expectedZh[i], zhAll.get(i).name);
            assertFalse("English locale leaked Chinese shortcut label: " + enAll.get(i).name,
                    han.matcher(enAll.get(i).name).find());
            assertTrue("Chinese locale should use localized shortcut label",
                    han.matcher(zhAll.get(i).name).find());
        }

        List<KeyboardShortcut> enMac = KeyboardShortcut.builtInShortcuts(enProvider, "macos");
        List<KeyboardShortcut> zhMac = KeyboardShortcut.builtInShortcuts(zhProvider, "macos");
        assertEquals(8, enMac.size());
        assertEquals(8, zhMac.size());
        assertEquals("Force Quit", enMac.get(enMac.size() - 1).name);
        assertEquals("强制退出", zhMac.get(zhMac.size() - 1).name);
        for (KeyboardShortcut shortcut : enMac) {
            assertFalse("English macOS shortcut leaked Chinese label: " + shortcut.name,
                    han.matcher(shortcut.name).find());
        }

        // Custom user labels are preserved alongside localized built-ins.
        store.saveShortcut(KeyboardShortcut.create("u1", "Screenshot", 0x53,
                KeyboardShortcut.MOD_WIN | KeyboardShortcut.MOD_SHIFT));
        List<KeyboardShortcut> withCustom = store.getAllShortcuts(enProvider);
        assertEquals(9, withCustom.size());
        assertEquals("Screenshot", withCustom.get(withCustom.size() - 1).name);
    }

    @Test
    public void shortcutUiSourcesUseLocaleContextAndHaveNoHardcodedChinese() throws Exception {
        Map<String, String> enStrings = parseStrings(
                resolveAndroidFile("src/main/res/values/strings_sidelantern.xml"));
        Map<String, String> zhStrings = parseStrings(
                resolveAndroidFile("src/main/res/values-zh-rCN/strings_sidelantern.xml"));

        String shortcutSource = readSource("src/main/java/com/limelight/binding/input/KeyboardShortcut.java");
        Matcher matcher = Pattern.compile("R\\.string\\.(sl_shortcut_[a-z_]+)").matcher(shortcutSource);
        Set<String> referencedKeys = new HashSet<>();
        while (matcher.find()) {
            referencedKeys.add(matcher.group(1));
        }
        assertFalse("KeyboardShortcut.java should reference localized shortcut resources",
                referencedKeys.isEmpty());
        for (String key : referencedKeys) {
            assertTrue("Missing EN shortcut resource: " + key, enStrings.containsKey(key));
            assertTrue("Missing zh-rCN shortcut resource: " + key, zhStrings.containsKey(key));
        }

        String barSource = readSource("src/main/java/com/limelight/ui/KeyboardShortcutBar.java");
        assertTrue("KeyboardShortcutBar must resolve shortcut labels with its Activity context",
                barSource.contains("store.getAllShortcuts(getContext())"));
        assertFalse("KeyboardShortcutBar must not resolve shortcut labels without a Context",
                barSource.contains("store.getAllShortcuts()"));

        String storeSource = readSource("src/main/java/com/limelight/binding/input/KeyboardShortcutStore.java");
        assertFalse("KeyboardShortcutStore must not discard the caller's wrapped locale context",
                storeSource.contains("this.context = context.getApplicationContext()"));
        assertTrue("KeyboardShortcutStore should expose a context-aware label lookup",
                storeSource.contains("getAllShortcuts(Context labelContext)"));

        Pattern han = Pattern.compile("[\\u4e00-\\u9fff]");
        String[] uiSources = new String[]{
                "src/main/java/com/limelight/binding/input/KeyboardShortcut.java",
                "src/main/java/com/limelight/binding/input/KeyboardShortcutStore.java",
                "src/main/java/com/limelight/ui/KeyboardShortcutBar.java",
                "src/main/java/com/limelight/ui/KeyboardShortcutsPanel.java",
                "src/main/java/com/limelight/ui/ComposeInputBar.java"
        };
        for (String path : uiSources) {
            String source = readSource(path);
            assertFalse("Hardcoded Chinese found in " + path,
                    han.matcher(source).find());
        }
    }

    private static File resolveAndroidFile(String relativePath) {
        File file = new File(relativePath);
        if (!file.exists()) {
            file = new File("app/" + relativePath);
        }
        return file;
    }

    private static String readSource(String relativePath) throws Exception {
        File file = resolveAndroidFile(relativePath);
        assertTrue("Missing source file at " + file.getPath(), file.exists());
        return new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8);
    }

    private static Map<String, String> parseStrings(File xmlFile) throws Exception {
        DocumentBuilderFactory factory = DocumentBuilderFactory.newInstance();
        factory.setExpandEntityReferences(false);
        Document doc = factory.newDocumentBuilder().parse(xmlFile);
        NodeList nodes = doc.getElementsByTagName("string");
        Map<String, String> map = new TreeMap<>();
        for (int i = 0; i < nodes.getLength(); i++) {
            Element el = (Element) nodes.item(i);
            map.put(el.getAttribute("name"), el.getTextContent());
        }
        return map;
    }

    private static Set<String> filterShortcutKeys(Map<String, String> source) {
        Set<String> keys = new HashSet<>();
        for (String key : source.keySet()) {
            if (key.startsWith("sl_shortcut_") || key.startsWith("sl_kb_") || key.startsWith("sl_compose_")) {
                keys.add(key);
            }
        }
        return keys;
    }

    private static List<String> extractPlaceholders(String format) {
        Pattern pattern = Pattern.compile("%(?:[0-9]+\\$)?[-#+ 0,(]*[0-9]*(?:\\.[0-9]+)?[a-zA-Z%]");
        Matcher matcher = pattern.matcher(format);
        List<String> placeholders = new ArrayList<>();
        while (matcher.find()) {
            placeholders.add(matcher.group());
        }
        return placeholders;
    }

    private static Map<Integer, String> buildResourceMap(Map<String, String> strings) throws Exception {
        Map<Integer, String> map = new HashMap<>();
        for (Map.Entry<String, String> entry : strings.entrySet()) {
            try {
                Field field = R.string.class.getField(entry.getKey());
                map.put(field.getInt(null), entry.getValue());
            } catch (NoSuchFieldException ignored) {
                // Not every string in the XML has a generated R field in this unit-test classpath.
            }
        }
        return map;
    }
}
