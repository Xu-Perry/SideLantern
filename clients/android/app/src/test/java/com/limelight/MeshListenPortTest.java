package com.limelight;

import com.limelight.network.MeshListenPort;

import org.junit.Test;
import org.w3c.dom.Document;
import org.w3c.dom.Element;
import org.w3c.dom.NodeList;

import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

import javax.xml.parsers.DocumentBuilderFactory;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;
import static org.junit.Assert.fail;

public class MeshListenPortTest {

    @Test
    public void exposesExpectedMobileDefaults() {
        assertEquals(41643, MeshListenPort.TAILSCALE_DEFAULT_PORT);
        assertEquals(11013, MeshListenPort.EASYTIER_DEFAULT_PORT);
        assertEquals(1024, MeshListenPort.MIN_CUSTOM_PORT);
        assertEquals(65535, MeshListenPort.MAX_CUSTOM_PORT);
    }

    @Test
    public void parsesValidInputsAndDefaults() {
        assertEquals(0, MeshListenPort.parseInput(null));
        assertEquals(0, MeshListenPort.parseInput(""));
        assertEquals(0, MeshListenPort.parseInput("   "));
        assertEquals(0, MeshListenPort.parseInput("0"));
        assertEquals(0, MeshListenPort.parseInput(" 0 "));
        assertEquals(0, MeshListenPort.parseInput("000"));
        assertEquals(1024, MeshListenPort.parseInput("1024"));
        assertEquals(41643, MeshListenPort.parseInput(" 41643 "));
        assertEquals(65535, MeshListenPort.parseInput("65535"));
    }

    @Test
    public void rejectsInvalidInputs() {
        List<String> invalid = Arrays.asList(
                "-1",
                "1",
                "80",
                "1023",
                "65536",
                "999999999999",
                "abc",
                "41643.0",
                "41643a",
                "+41643",
                "41 643",
                "0x1000"
        );
        for (String raw : invalid) {
            try {
                MeshListenPort.parseInput(raw);
                fail("Expected IllegalArgumentException for input: " + raw);
            } catch (IllegalArgumentException expected) {
                // expected
            }
        }
    }

    @Test
    public void validatesNormalizesAndSanitizesPorts() {
        assertTrue(MeshListenPort.isValid(0));
        assertTrue(MeshListenPort.isValid(1024));
        assertTrue(MeshListenPort.isValid(65535));
        assertFalse(MeshListenPort.isValid(-5));
        assertFalse(MeshListenPort.isValid(1023));
        assertFalse(MeshListenPort.isValid(65536));

        assertEquals(0, MeshListenPort.validate(0));
        assertEquals(12345, MeshListenPort.validate(12345));

        assertEquals(0, MeshListenPort.normalizeStored(-1));
        assertEquals(0, MeshListenPort.normalizeStored(80));
        assertEquals(0, MeshListenPort.normalizeStored(65536));
        assertEquals(41643, MeshListenPort.normalizeStored(41643));

        assertEquals(0, MeshListenPort.sanitizeReportedPort(-1));
        assertEquals(0, MeshListenPort.sanitizeReportedPort(0));
        assertEquals(0, MeshListenPort.sanitizeReportedPort(65536));
        assertEquals(54321, MeshListenPort.sanitizeReportedPort(54321));
    }

    @Test
    public void listenPortStringsHaveFullEnAndZhParity() throws Exception {
        File enFile = resolveAndroidFile("src/main/res/values/strings_sidelantern.xml");
        File zhFile = resolveAndroidFile("src/main/res/values-zh-rCN/strings_sidelantern.xml");
        assertTrue("Missing EN strings_sidelantern.xml", enFile.exists());
        assertTrue("Missing zh-rCN strings_sidelantern.xml", zhFile.exists());

        Map<String, String> enStrings = parseStrings(enFile);
        Map<String, String> zhStrings = parseStrings(zhFile);

        List<String> requiredKeys = Arrays.asList(
                "sl_mesh_listen_port_heading",
                "sl_mesh_listen_port_save",
                "sl_mesh_listen_port_fallback_notice",
                "sl_mesh_listen_port_invalid",
                "sl_mesh_listen_port_saved",
                "sl_mesh_listen_port_saved_restarting",
                "sl_mesh_listen_port_reset",
                "sl_mesh_listen_port_reset_restarting",
                "sl_ts_listen_port_label",
                "sl_ts_listen_port_fallback_label",
                "sl_ts_listen_port_fallback_unknown",
                "sl_ts_listen_port_placeholder",
                "sl_ts_listen_port_hint",
                "sl_et_listen_port_label",
                "sl_et_listen_port_fallback_label",
                "sl_et_listen_port_fallback_unknown",
                "sl_et_listen_port_placeholder",
                "sl_et_listen_port_hint"
        );

        Pattern han = Pattern.compile("[\\u4e00-\\u9fff]");
        for (String key : requiredKeys) {
            assertTrue("Missing EN string: " + key, enStrings.containsKey(key));
            assertTrue("Missing zh-rCN string: " + key, zhStrings.containsKey(key));
            String enVal = enStrings.get(key);
            String zhVal = zhStrings.get(key);
            assertFalse("Blank EN string: " + key, enVal == null || enVal.trim().isEmpty());
            assertFalse("Blank zh-rCN string: " + key, zhVal == null || zhVal.trim().isEmpty());
            assertFalse("Unexpected Chinese characters in EN string " + key + ": " + enVal,
                    han.matcher(enVal).find());
            assertEquals("Placeholder mismatch for " + key,
                    extractPlaceholders(enVal), extractPlaceholders(zhVal));
        }
    }

    private static File resolveAndroidFile(String relativePath) {
        File file = new File(relativePath);
        if (!file.exists()) {
            file = new File("app/" + relativePath);
        }
        return file;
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

    private static List<String> extractPlaceholders(String format) {
        Pattern pattern = Pattern.compile("%(?:[0-9]+\\$)?[-#+ 0,(]*[0-9]*(?:\\.[0-9]+)?[a-zA-Z%]");
        Matcher matcher = pattern.matcher(format);
        List<String> placeholders = new ArrayList<>();
        while (matcher.find()) {
            placeholders.add(matcher.group());
        }
        return placeholders;
    }
}
