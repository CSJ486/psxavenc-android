package com.example.jpsxdec;

import java.util.Arrays;

/**
 * Pure-Java CD-ROM XA sector formatter and EDC/ECC checksum generator
 * ported from jpsxdec.cdreaders.SectorErrorCorrection, CdSectorHeader, and CdSectorXaSubHeader.
 */
public final class JpsxdecCdSectorBuilder {

    public static final int SECTOR_SIZE_2352 = 2352;
    public static final int SECTOR_SIZE_2336 = 2336;
    public static final int SECTOR_SIZE_2048 = 2048;

    public static final int SUBMODE_EOR = 0x01;
    public static final int SUBMODE_VIDEO = 0x02;
    public static final int SUBMODE_AUDIO = 0x04;
    public static final int SUBMODE_DATA = 0x08;
    public static final int SUBMODE_TRIGGER = 0x10;
    public static final int SUBMODE_FORM2 = 0x20;
    public static final int SUBMODE_REALTIME = 0x40;
    public static final int SUBMODE_EOF = 0x80;

    private static final int L2_P = 43 * 2 * 2;
    private static final int L2_Q = 26 * 2 * 2;

    private final byte[] bcdScratch = new byte[4];

    private static byte toBcd(int value) {
        return (byte) (((value / 10) << 4) | (value % 10));
    }

    /**
     * Initializes a 2352-byte Mode 2 raw sector sync header, MSF BCD timecode, Mode=2,
     * and duplicated 8-byte XA subheader.
     */
    public static void initMode2RawHeader(
            byte[] sector2352,
            int lba,
            int fileNumber,
            int channelNumber,
            int submode,
            int codingInfo
    ) {
        Arrays.fill(sector2352, 0, SECTOR_SIZE_2352, (byte) 0);
        // 12-byte sync header: 00 FF*10 00
        sector2352[0] = 0x00;
        for (int i = 1; i <= 10; i++) {
            sector2352[i] = (byte) 0xFF;
        }
        sector2352[11] = 0x00;

        int t = lba + 150;
        sector2352[12] = toBcd(t / 4500);
        sector2352[13] = toBcd((t / 75) % 60);
        sector2352[14] = toBcd(t % 75);
        sector2352[15] = 0x02; // Mode 2

        writeXaSubheader(sector2352, 16, fileNumber, channelNumber, submode, codingInfo);
    }

    /**
     * Writes the duplicated 4+4 byte XA subheader at {@code offset}.
     */
    public static void writeXaSubheader(
            byte[] buf,
            int offset,
            int fileNumber,
            int channelNumber,
            int submode,
            int codingInfo
    ) {
        byte f = (byte) (fileNumber & 0xFF);
        byte c = (byte) (channelNumber & 0x1F);
        byte s = (byte) (submode & 0xFF);
        byte ci = (byte) (codingInfo & 0xFF);

        buf[offset] = f;
        buf[offset + 1] = c;
        buf[offset + 2] = s;
        buf[offset + 3] = ci;
        buf[offset + 4] = f;
        buf[offset + 5] = c;
        buf[offset + 6] = s;
        buf[offset + 7] = ci;
    }

    /**
     * Writes an MDEC 32-byte STR sector header at {@code sector[headerOffset .. headerOffset+32]}.
     */
    public static void writeStrVideoSectorHeader(
            byte[] sector,
            int headerOffset,
            int strVideoId,
            int chunkIndex,
            int chunkCount,
            int frameIndex,
            int bytesUsed,
            int width,
            int height,
            byte[] mdecFrameHeader8
    ) {
        Arrays.fill(sector, headerOffset, headerOffset + 32, (byte) 0);
        // Magic 0x0160
        sector[headerOffset] = 0x60;
        sector[headerOffset + 1] = 0x01;
        // Track type / ID (default 0x8001)
        sector[headerOffset + 2] = (byte) (strVideoId & 0xFF);
        sector[headerOffset + 3] = (byte) ((strVideoId >>> 8) & 0xFF);
        // Chunk index & total chunks
        sector[headerOffset + 4] = (byte) (chunkIndex & 0xFF);
        sector[headerOffset + 5] = (byte) ((chunkIndex >>> 8) & 0xFF);
        sector[headerOffset + 6] = (byte) (chunkCount & 0xFF);
        sector[headerOffset + 7] = (byte) ((chunkCount >>> 8) & 0xFF);
        // Frame index (LE 32)
        sector[headerOffset + 8] = (byte) (frameIndex & 0xFF);
        sector[headerOffset + 9] = (byte) ((frameIndex >>> 8) & 0xFF);
        sector[headerOffset + 10] = (byte) ((frameIndex >>> 16) & 0xFF);
        sector[headerOffset + 11] = (byte) ((frameIndex >>> 24) & 0xFF);
        // Bytes used (LE 32)
        sector[headerOffset + 12] = (byte) (bytesUsed & 0xFF);
        sector[headerOffset + 13] = (byte) ((bytesUsed >>> 8) & 0xFF);
        sector[headerOffset + 14] = (byte) ((bytesUsed >>> 16) & 0xFF);
        sector[headerOffset + 15] = (byte) ((bytesUsed >>> 24) & 0xFF);
        // Width & Height (LE 16)
        sector[headerOffset + 16] = (byte) (width & 0xFF);
        sector[headerOffset + 17] = (byte) ((width >>> 8) & 0xFF);
        sector[headerOffset + 18] = (byte) (height & 0xFF);
        sector[headerOffset + 19] = (byte) ((height >>> 8) & 0xFF);
        // First 8 bytes of MDEC bitstream frame header (0x014..0x01B)
        System.arraycopy(mdecFrameHeader8, 0, sector, headerOffset + 20, 8);
    }

    public static int computeEdc(byte[] data, int start, int end) {
        int edc = 0;
        final int[] crcTable = JpsxdecTables.EDC_CRC_TABLE;
        for (int i = start; i < end; i++) {
            edc = crcTable[(edc ^ data[i]) & 0xFF] ^ (edc >>> 8);
        }
        return edc;
    }

    /**
     * Populates Mode 2 Form 1 EDC + Reed-Solomon ECC P & Q (or Form 2 EDC) on a 2352-byte sector,
     * ported directly from jpsxdec.cdreaders.SectorErrorCorrection.rebuildErrorCorrection.
     */
    public void rebuildErrorCorrection(byte[] rawSector2352, int form) {
        if (form == 1) {
            int edc = computeEdc(rawSector2352, 0x10, 0x818);
            rawSector2352[0x818] = (byte) (edc & 0xFF);
            rawSector2352[0x819] = (byte) ((edc >>> 8) & 0xFF);
            rawSector2352[0x81A] = (byte) ((edc >>> 16) & 0xFF);
            rawSector2352[0x81B] = (byte) ((edc >>> 24) & 0xFF);

            System.arraycopy(rawSector2352, 12, bcdScratch, 0, 4);
            Arrays.fill(rawSector2352, 12, 16, (byte) 0);
            Arrays.fill(rawSector2352, 0x81C, 0x930, (byte) 0);

            generateEccP(rawSector2352, 12, rawSector2352, 0x81C);
            generateEccQ(rawSector2352, 12, rawSector2352, 0x8C8);

            System.arraycopy(bcdScratch, 0, rawSector2352, 12, 4);
        } else {
            int edc = computeEdc(rawSector2352, 0x10, 0x92C);
            rawSector2352[0x92C] = (byte) (edc & 0xFF);
            rawSector2352[0x92D] = (byte) ((edc >>> 8) & 0xFF);
            rawSector2352[0x92E] = (byte) ((edc >>> 16) & 0xFF);
            rawSector2352[0x92F] = (byte) ((edc >>> 24) & 0xFF);
        }
    }

    private static void generateEccP(byte[] data, int dataOffset, byte[] output, int outputOffset) {
        final short[] log = JpsxdecTables.RS_L12_LOG;
        final short[] alog = JpsxdecTables.RS_L12_ALOG;
        final short[][] dp = JpsxdecTables.RS_DP;

        for (int j = 0; j < 43; j++, outputOffset += 2, dataOffset += 2) {
            for (int i = 0; i < 24; i++) {
                final int rowOff = dataOffset + i * 86;
                final short dp0 = dp[0][i];
                final short dp1 = dp[1][i];
                for (int n = 0; n < 2; n++) {
                    int cdata = data[rowOff + n] & 0xFF;
                    if (cdata == 0) continue;
                    int base = log[cdata];
                    int s0 = base + dp0;
                    if (s0 >= 255) s0 -= 255;
                    int s1 = base + dp1;
                    if (s1 >= 255) s1 -= 255;
                    output[outputOffset + n] ^= (byte) alog[s0];
                    output[outputOffset + 86 + n] ^= (byte) alog[s1];
                }
            }
        }
    }

    private static void generateEccQ(byte[] data, int dataOffset, byte[] output, int outputOffset) {
        final short[] log = JpsxdecTables.RS_L12_LOG;
        final short[] alog = JpsxdecTables.RS_L12_ALOG;
        final short[][] dq = JpsxdecTables.RS_DQ;
        final int mod = 4 + 0x800 + 4 + 8 + L2_P; // 2236

        for (int j = 0; j < 26; j++, outputOffset += 2) {
            final int baseJ = j * 86;
            for (int i = 0; i < 43; i++) {
                final int colOff = (baseJ + i * 88) % mod;
                final short dq0 = dq[0][i];
                final short dq1 = dq[1][i];
                for (int n = 0; n < 2; n++) {
                    int idx = colOff + n;
                    if (idx >= mod) idx -= mod;
                    int cdata = data[dataOffset + idx] & 0xFF;
                    if (cdata == 0) continue;
                    int base = log[cdata];
                    int s0 = base + dq0;
                    if (s0 >= 255) s0 -= 255;
                    int s1 = base + dq1;
                    if (s1 >= 255) s1 -= 255;
                    output[outputOffset + n] ^= (byte) alog[s0];
                    output[outputOffset + 52 + n] ^= (byte) alog[s1];
                }
            }
        }
    }
}
