package com.limelight.ui;

import android.content.Context;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;

/**
 * Lightweight offline Chinese Pinyin candidate engine for the Android TV on-screen keyboard.
 *
 * <p>Pure Java lookup and paging logic (JVM-testable) backed by {@code assets/tv_pinyin_dict.txt}
 * (~23 KB, 3750+ GB2312 Level-1 characters + 420+ high-frequency phrases). Supports exact word/char
 * lookup, greedy multi-syllable sentence composition, prefix-syllable step-by-step selection, and
 * incomplete-syllable live preview.
 */
public final class TvPinyinEngine {

    public static final int PAGE_SIZE = 4;
    public static final String ASSET_NAME = "tv_pinyin_dict.txt";
    private static final int MAX_CANDIDATES = 48;

    public static final class Candidate {
        public final String text;
        public final int consumedLength;

        public Candidate(String text, int consumedLength) {
            this.text = text;
            this.consumedLength = consumedLength;
        }
    }

    private final Map<String, List<String>> exactMap = new HashMap<>();
    private final List<String> sortedKeys = new ArrayList<>();
    private int maxKeyLength = 0;

    public TvPinyinEngine() {}

    public static TvPinyinEngine loadFromAssets(Context context) {
        TvPinyinEngine engine = new TvPinyinEngine();
        if (context == null) {
            return engine;
        }
        try (InputStream is = context.getAssets().open(ASSET_NAME);
             BufferedReader reader = new BufferedReader(new InputStreamReader(is, StandardCharsets.UTF_8))) {
            engine.loadFromReader(reader);
        } catch (IOException ignored) {
            // Gracefully degrade to empty dictionary if asset is unavailable.
        }
        return engine;
    }

    public void loadFromReader(BufferedReader reader) throws IOException {
        exactMap.clear();
        sortedKeys.clear();
        maxKeyLength = 0;

        String line;
        while ((line = reader.readLine()) != null) {
            int tab = line.indexOf('\t');
            if (tab <= 0 || tab >= line.length() - 1) {
                continue;
            }
            String key = line.substring(0, tab).trim().toLowerCase(Locale.ROOT);
            if (key.isEmpty()) {
                continue;
            }
            String valuesRaw = line.substring(tab + 1).trim();
            if (valuesRaw.isEmpty()) {
                continue;
            }
            String[] parts = valuesRaw.split(" ");
            List<String> list = exactMap.get(key);
            if (list == null) {
                list = new ArrayList<>(parts.length);
                exactMap.put(key, list);
                sortedKeys.add(key);
                if (key.length() > maxKeyLength) {
                    maxKeyLength = key.length();
                }
            }
            for (String word : parts) {
                if (!word.isEmpty() && !list.contains(word)) {
                    list.add(word);
                }
            }
        }
        Collections.sort(sortedKeys);
    }

    public boolean isLoaded() {
        return !exactMap.isEmpty();
    }

    /**
     * Looks up ranked candidates for {@code rawPinyin}.
     */
    public List<Candidate> lookup(String rawPinyin) {
        String query = normalizePinyin(rawPinyin);
        if (query.isEmpty() || exactMap.isEmpty()) {
            return Collections.emptyList();
        }

        LinkedHashMap<String, Candidate> ordered = new LinkedHashMap<>();

        // 1) Exact match for full input (e.g. "nihao" -> "你好", "ni" -> "你", "尼", ...)
        List<String> exact = exactMap.get(query);
        if (exact != null) {
            for (String word : exact) {
                addCandidate(ordered, word, query.length());
            }
        }

        // 2) Greedy multi-syllable composition when input spans multiple syllables (e.g. "nihaoma")
        if (query.length() >= 2) {
            String composed = composeGreedy(query);
            if (composed != null && !composed.isEmpty()) {
                addCandidate(ordered, composed, query.length());
            }
        }

        // 3) Longest prefix matches so user can commit syllable-by-syllable ("nihao" -> commit "你", keep "hao")
        int maxPrefix = Math.min(query.length() - 1, maxKeyLength);
        for (int len = maxPrefix; len >= 1 && ordered.size() < MAX_CANDIDATES; len--) {
            String prefix = query.substring(0, len);
            List<String> prefixWords = exactMap.get(prefix);
            if (prefixWords != null) {
                for (String word : prefixWords) {
                    addCandidate(ordered, word, len);
                    if (ordered.size() >= MAX_CANDIDATES) {
                        break;
                    }
                }
            }
        }

        // 4) Incomplete syllable live preview (e.g. "zh" -> matches "zhong", "zhe", "zhi")
        if (ordered.size() < PAGE_SIZE) {
            int startIdx = lowerBound(sortedKeys, query);
            for (int i = startIdx; i < sortedKeys.size() && ordered.size() < MAX_CANDIDATES; i++) {
                String key = sortedKeys.get(i);
                if (!key.startsWith(query)) {
                    break;
                }
                List<String> words = exactMap.get(key);
                if (words != null && !words.isEmpty()) {
                    addCandidate(ordered, words.get(0), query.length());
                }
            }
        }

        return new ArrayList<>(ordered.values());
    }

    public static String normalizePinyin(String raw) {
        if (raw == null || raw.isEmpty()) {
            return "";
        }
        StringBuilder sb = new StringBuilder(raw.length());
        for (int i = 0; i < raw.length(); i++) {
            char c = raw.charAt(i);
            if (c >= 'A' && c <= 'Z') {
                sb.append((char) (c - 'A' + 'a'));
            } else if (c >= 'a' && c <= 'z') {
                sb.append(c);
            }
        }
        return sb.toString();
    }

    public static int pageCount(int totalCandidates) {
        if (totalCandidates <= 0) {
            return 0;
        }
        return (totalCandidates + PAGE_SIZE - 1) / PAGE_SIZE;
    }

    public static List<Candidate> pageSlice(List<Candidate> all, int pageIndex) {
        if (all == null || all.isEmpty()) {
            return Collections.emptyList();
        }
        int pages = pageCount(all.size());
        int clampedPage = Math.max(0, Math.min(pageIndex, pages - 1));
        int from = clampedPage * PAGE_SIZE;
        int to = Math.min(all.size(), from + PAGE_SIZE);
        return all.subList(from, to);
    }

    private String composeGreedy(String query) {
        StringBuilder sb = new StringBuilder();
        int pos = 0;
        int segments = 0;
        while (pos < query.length()) {
            int maxLen = Math.min(query.length() - pos, maxKeyLength);
            String bestWord = null;
            int bestLen = 0;
            for (int len = maxLen; len >= 1; len--) {
                String sub = query.substring(pos, pos + len);
                List<String> words = exactMap.get(sub);
                if (words != null && !words.isEmpty()) {
                    bestWord = words.get(0);
                    bestLen = len;
                    break;
                }
            }
            if (bestWord == null) {
                return null;
            }
            sb.append(bestWord);
            pos += bestLen;
            segments++;
        }
        return segments >= 2 ? sb.toString() : null;
    }

    private static void addCandidate(LinkedHashMap<String, Candidate> ordered, String text, int consumedLen) {
        if (ordered.size() >= MAX_CANDIDATES || text == null || text.isEmpty()) {
            return;
        }
        if (!ordered.containsKey(text)) {
            ordered.put(text, new Candidate(text, consumedLen));
        }
    }

    private static int lowerBound(List<String> list, String target) {
        int lo = 0;
        int hi = list.size();
        while (lo < hi) {
            int mid = (lo + hi) >>> 1;
            if (list.get(mid).compareTo(target) < 0) {
                lo = mid + 1;
            } else {
                hi = mid;
            }
        }
        return lo;
    }
}
