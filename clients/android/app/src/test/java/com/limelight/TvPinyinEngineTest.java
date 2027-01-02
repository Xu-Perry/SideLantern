package com.limelight;

import com.limelight.ui.TvPinyinEngine;
import com.limelight.ui.TvPinyinEngine.Candidate;

import org.junit.BeforeClass;
import org.junit.Test;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.List;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertTrue;

public class TvPinyinEngineTest {

    private static TvPinyinEngine engine;

    @BeforeClass
    public static void loadBundledDictionary() throws Exception {
        File dictFile = new File("src/main/assets/tv_pinyin_dict.txt");
        if (!dictFile.isFile()) {
            dictFile = new File("app/src/main/assets/tv_pinyin_dict.txt");
        }
        assertTrue("Bundled pinyin asset must exist at " + dictFile.getAbsolutePath(), dictFile.isFile());
        engine = new TvPinyinEngine();
        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(new FileInputStream(dictFile), StandardCharsets.UTF_8))) {
            engine.loadFromReader(reader);
        }
        assertTrue(engine.isLoaded());
    }

    @Test
    public void commonPhrasesRankFirstAndConsumeFullQuery() {
        List<Candidate> nihao = engine.lookup("nihao");
        assertFalse(nihao.isEmpty());
        assertEquals("你好", nihao.get(0).text);
        assertEquals(5, nihao.get(0).consumedLength);

        List<Candidate> diannao = engine.lookup("diannao");
        assertFalse(diannao.isEmpty());
        assertEquals("电脑", diannao.get(0).text);
        assertEquals(7, diannao.get(0).consumedLength);

        List<Candidate> zhongwen = engine.lookup("zhongwen");
        assertFalse(zhongwen.isEmpty());
        assertEquals("中文", zhongwen.get(0).text);
    }

    @Test
    public void prefixSyllableCandidatesAllowStepByStepCommit() {
        List<Candidate> list = engine.lookup("nihao");
        boolean foundSingleNi = false;
        for (Candidate c : list) {
            if ("你".equals(c.text) && c.consumedLength == 2) {
                foundSingleNi = true;
                break;
            }
        }
        assertTrue("Expected prefix candidate '你' consuming 2 chars", foundSingleNi);
    }

    @Test
    public void greedyCompositionHandlesMultiSyllableInput() {
        List<Candidate> list = engine.lookup("nihaoma");
        assertFalse(list.isEmpty());
        assertEquals("你好吗", list.get(0).text);
        assertEquals(7, list.get(0).consumedLength);
    }

    @Test
    public void incompleteSyllableProvidesLivePreviewCandidates() {
        List<Candidate> zh = engine.lookup("zh");
        assertFalse("Incomplete syllable 'zh' should preview candidates", zh.isEmpty());
    }

    @Test
    public void pagingSlicesStrictlyIntoFourSlotsPerPage() {
        List<Candidate> shi = engine.lookup("shi");
        assertTrue("Common syllable 'shi' should span multiple 4-slot pages", shi.size() > TvPinyinEngine.PAGE_SIZE);
        int pages = TvPinyinEngine.pageCount(shi.size());
        assertTrue(pages >= 2);

        List<Candidate> p0 = TvPinyinEngine.pageSlice(shi, 0);
        List<Candidate> p1 = TvPinyinEngine.pageSlice(shi, 1);
        assertEquals(TvPinyinEngine.PAGE_SIZE, p0.size());
        assertTrue(!p1.isEmpty() && p1.size() <= TvPinyinEngine.PAGE_SIZE);
        assertFalse(p0.get(0).text.equals(p1.get(0).text));
    }
}
