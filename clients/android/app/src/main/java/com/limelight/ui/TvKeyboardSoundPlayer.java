package com.limelight.ui;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.SoundPool;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.util.EnumMap;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Lightweight synthesized UI sound effects for the Android TV on-screen keyboard.
 *
 * <p>Uses {@link SoundPool} with {@link AudioAttributes#USAGE_ASSISTANCE_SONIFICATION} (never
 * requesting audio focus) so host game audio continues uninterrupted. Tiny mono 16-bit PCM WAV
 * cues (~2-5 KB each) are synthesized once into app cache with zero external audio assets.
 */
public final class TvKeyboardSoundPlayer {

    public enum Cue {
        MOVE("move.wav", 0.78f),
        TYPE("type.wav", 0.96f),
        BACKSPACE("backspace.wav", 0.92f),
        ACTION("action.wav", 0.94f),
        OPEN("open.wav", 0.88f),
        CLOSE("close.wav", 0.85f);

        public final String fileName;
        public final float volume;

        Cue(String fileName, float volume) {
            this.fileName = fileName;
            this.volume = volume;
        }
    }

    public static final int SAMPLE_RATE = 44100;
    private static final String CACHE_DIR_NAME = "sl_tv_kb_sfx_v2";

    private final SoundPool soundPool;
    private final Map<Cue, Integer> soundIds = new EnumMap<>(Cue.class);
    private final Map<Integer, Boolean> loadedIds = new java.util.concurrent.ConcurrentHashMap<>();
    private final ExecutorService initExecutor;
    private volatile boolean released = false;

    public TvKeyboardSoundPlayer(Context context) {
        AudioAttributes attrs = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_ASSISTANCE_SONIFICATION)
                .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION)
                .build();
        this.soundPool = new SoundPool.Builder()
                .setMaxStreams(4)
                .setAudioAttributes(attrs)
                .build();
        this.soundPool.setOnLoadCompleteListener((pool, sampleId, status) -> {
            if (status == 0) {
                loadedIds.put(sampleId, Boolean.TRUE);
            }
        });
        this.initExecutor = Executors.newSingleThreadExecutor(r -> {
            Thread t = new Thread(r, "SideLantern-TvKbSfx");
            t.setDaemon(true);
            return t;
        });

        final File cacheRoot = context != null ? context.getCacheDir() : null;
        if (cacheRoot != null) {
            this.initExecutor.execute(() -> prepareCues(cacheRoot));
        }
    }

    private void prepareCues(File cacheRoot) {
        if (released) {
            return;
        }
        File dir = new File(cacheRoot, CACHE_DIR_NAME);
        if (!dir.exists() && !dir.mkdirs()) {
            return;
        }
        for (Cue cue : Cue.values()) {
            if (released) {
                return;
            }
            File file = new File(dir, cue.fileName);
            if (!file.isFile() || file.length() <= 44L) {
                byte[] wav = generateWavBytes(cue);
                try (FileOutputStream fos = new FileOutputStream(file)) {
                    fos.write(wav);
                } catch (IOException ignored) {
                    continue;
                }
            }
            if (!released) {
                int id = soundPool.load(file.getAbsolutePath(), 1);
                if (id != 0) {
                    soundIds.put(cue, id);
                }
            }
        }
    }

    public void play(Cue cue) {
        if (released || cue == null) {
            return;
        }
        Integer id = soundIds.get(cue);
        if (id == null || !Boolean.TRUE.equals(loadedIds.get(id))) {
            return;
        }
        soundPool.play(id, cue.volume, cue.volume, 1, 0, 1.0f);
    }

    public void release() {
        if (released) {
            return;
        }
        released = true;
        initExecutor.shutdownNow();
        soundPool.release();
        soundIds.clear();
        loadedIds.clear();
    }

    /**
     * Synthesizes a complete 16-bit mono PCM WAV byte array for the given cue.
     * Pure JVM-testable with zero Android runtime dependencies.
     */
    public static byte[] generateWavBytes(Cue cue) {
        short[] pcm = synthesizePcm(cue);
        return encodeMonoPcm16Wav(pcm, SAMPLE_RATE);
    }

    static short[] synthesizePcm(Cue cue) {
        switch (cue) {
            case MOVE:
                return synthSweep(22, 540.0, 430.0, 0.58, 0.22, 7.5);
            case TYPE:
                return synthSweep(28, 940.0, 740.0, 0.78, 0.28, 6.2);
            case BACKSPACE:
                return synthSweep(32, 620.0, 340.0, 0.74, 0.16, 5.5);
            case ACTION:
                return synthTwoTone(22, 680.0, 28, 1020.0, 0.74);
            case OPEN:
                return synthTwoTone(28, 523.25, 36, 783.99, 0.68);
            case CLOSE:
                return synthTwoTone(26, 659.25, 32, 440.0, 0.64);
            default:
                return new short[0];
        }
    }

    private static short[] synthSweep(int durationMs,
                                      double startFreqHz,
                                      double endFreqHz,
                                      double peakAmplitude,
                                      double harmonicRatio,
                                      double decayRate) {
        int sampleCount = Math.max(1, (SAMPLE_RATE * durationMs) / 1000);
        short[] out = new short[sampleCount];
        int attackSamples = Math.max(1, (SAMPLE_RATE * 2) / 1000); // 2ms click-free attack
        int releaseSamples = Math.max(1, (SAMPLE_RATE * 3) / 1000);
        double phase = 0.0;
        double harmonicPhase = 0.0;

        for (int i = 0; i < sampleCount; i++) {
            double t = (double) i / sampleCount;
            double freq = startFreqHz + (endFreqHz - startFreqHz) * t;
            phase += 2.0 * Math.PI * freq / SAMPLE_RATE;
            harmonicPhase += 2.0 * Math.PI * (freq * 1.55) / SAMPLE_RATE;

            double env = Math.exp(-decayRate * t);
            if (i < attackSamples) {
                env *= (double) i / attackSamples;
            }
            int remaining = sampleCount - 1 - i;
            if (remaining < releaseSamples) {
                env *= (double) remaining / releaseSamples;
            }

            double sample = (Math.sin(phase) + harmonicRatio * Math.sin(harmonicPhase))
                    / (1.0 + harmonicRatio);
            out[i] = clampToPcm16(sample * peakAmplitude * env);
        }
        return out;
    }

    private static short[] synthTwoTone(int firstMs,
                                        double firstFreqHz,
                                        int secondMs,
                                        double secondFreqHz,
                                        double peakAmplitude) {
        int n1 = Math.max(1, (SAMPLE_RATE * firstMs) / 1000);
        int n2 = Math.max(1, (SAMPLE_RATE * secondMs) / 1000);
        short[] out = new short[n1 + n2];
        fillToneSegment(out, 0, n1, firstFreqHz, peakAmplitude * 0.85, 5.5);
        fillToneSegment(out, n1, n2, secondFreqHz, peakAmplitude, 6.5);
        return out;
    }

    private static void fillToneSegment(short[] dst,
                                        int offset,
                                        int length,
                                        double freqHz,
                                        double amplitude,
                                        double decayRate) {
        int attackSamples = Math.max(1, (SAMPLE_RATE * 2) / 1000);
        int releaseSamples = Math.max(1, (SAMPLE_RATE * 3) / 1000);
        double phase = 0.0;
        for (int i = 0; i < length; i++) {
            double t = (double) i / length;
            phase += 2.0 * Math.PI * freqHz / SAMPLE_RATE;
            double env = Math.exp(-decayRate * t);
            if (i < attackSamples) {
                env *= (double) i / attackSamples;
            }
            int remaining = length - 1 - i;
            if (remaining < releaseSamples) {
                env *= (double) remaining / releaseSamples;
            }
            double sample = (Math.sin(phase) + 0.18 * Math.sin(phase * 2.0)) / 1.18;
            dst[offset + i] = clampToPcm16(sample * amplitude * env);
        }
    }

    private static short clampToPcm16(double normalized) {
        double clamped = Math.max(-0.98, Math.min(0.98, normalized));
        return (short) Math.round(clamped * Short.MAX_VALUE);
    }

    static byte[] encodeMonoPcm16Wav(short[] pcm, int sampleRate) {
        int dataBytes = pcm.length * 2;
        int totalBytes = 44 + dataBytes;
        byte[] wav = new byte[totalBytes];

        // RIFF header
        wav[0] = 'R'; wav[1] = 'I'; wav[2] = 'F'; wav[3] = 'F';
        writeIntLE(wav, 4, 36 + dataBytes);
        wav[8] = 'W'; wav[9] = 'A'; wav[10] = 'V'; wav[11] = 'E';

        // fmt chunk
        wav[12] = 'f'; wav[13] = 'm'; wav[14] = 't'; wav[15] = ' ';
        writeIntLE(wav, 16, 16);             // PCM subchunk size
        writeShortLE(wav, 20, 1);            // AudioFormat = 1 (PCM)
        writeShortLE(wav, 22, 1);            // NumChannels = 1 (Mono)
        writeIntLE(wav, 24, sampleRate);     // SampleRate
        writeIntLE(wav, 28, sampleRate * 2); // ByteRate
        writeShortLE(wav, 32, 2);            // BlockAlign
        writeShortLE(wav, 34, 16);           // BitsPerSample

        // data chunk
        wav[36] = 'd'; wav[37] = 'a'; wav[38] = 't'; wav[39] = 'a';
        writeIntLE(wav, 40, dataBytes);

        int idx = 44;
        for (short s : pcm) {
            wav[idx++] = (byte) (s & 0xFF);
            wav[idx++] = (byte) ((s >>> 8) & 0xFF);
        }
        return wav;
    }

    private static void writeIntLE(byte[] buf, int offset, int value) {
        buf[offset] = (byte) (value & 0xFF);
        buf[offset + 1] = (byte) ((value >>> 8) & 0xFF);
        buf[offset + 2] = (byte) ((value >>> 16) & 0xFF);
        buf[offset + 3] = (byte) ((value >>> 24) & 0xFF);
    }

    private static void writeShortLE(byte[] buf, int offset, int value) {
        buf[offset] = (byte) (value & 0xFF);
        buf[offset + 1] = (byte) ((value >>> 8) & 0xFF);
    }
}
