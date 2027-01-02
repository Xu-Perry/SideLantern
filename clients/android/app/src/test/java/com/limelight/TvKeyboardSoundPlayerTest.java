package com.limelight;

import com.limelight.ui.TvKeyboardSoundPlayer;
import com.limelight.ui.TvKeyboardSoundPlayer.Cue;

import org.junit.Test;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertTrue;

public class TvKeyboardSoundPlayerTest {

    @Test
    public void everyCueProducesValidClickFreeMonoPcm16Wav() {
        for (Cue cue : Cue.values()) {
            byte[] wav = TvKeyboardSoundPlayer.generateWavBytes(cue);
            assertTrue("WAV too small for " + cue, wav.length > 44);
            assertEquals('R', wav[0]);
            assertEquals('I', wav[1]);
            assertEquals('F', wav[2]);
            assertEquals('F', wav[3]);
            assertEquals('W', wav[8]);
            assertEquals('A', wav[9]);
            assertEquals('V', wav[10]);
            assertEquals('E', wav[11]);
            assertEquals('d', wav[36]);
            assertEquals('a', wav[37]);
            assertEquals('t', wav[38]);
            assertEquals('a', wav[39]);

            int dataSize = (wav[40] & 0xFF)
                    | ((wav[41] & 0xFF) << 8)
                    | ((wav[42] & 0xFF) << 16)
                    | ((wav[43] & 0xFF) << 24);
            assertEquals(wav.length - 44, dataSize);
            assertEquals(0, dataSize % 2);

            // Verify non-silent audio with click-free zero-crossing endpoints.
            int sampleCount = dataSize / 2;
            short firstSample = readShortLE(wav, 44);
            short lastSample = readShortLE(wav, 44 + (sampleCount - 1) * 2);
            assertEquals("First sample should start at zero for " + cue, 0, firstSample);
            assertEquals("Last sample should decay to zero for " + cue, 0, lastSample);

            int peak = 0;
            for (int i = 0; i < sampleCount; i++) {
                int abs = Math.abs(readShortLE(wav, 44 + i * 2));
                if (abs > peak) {
                    peak = abs;
                }
            }
            assertTrue("Peak amplitude too quiet for " + cue + ": " + peak, peak > 2000);
            assertTrue("Peak amplitude clipped for " + cue + ": " + peak, peak < Short.MAX_VALUE);
        }
    }

    private static short readShortLE(byte[] buf, int offset) {
        return (short) ((buf[offset] & 0xFF) | ((buf[offset + 1] & 0xFF) << 8));
    }
}
