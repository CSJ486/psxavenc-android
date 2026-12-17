package com.example.jpsxdec;

/**
 * Pure-Java lookup tables ported from jPSXdec:
 * - PS1 MDEC cosine matrix (PsxMdecIDCT_double)
 * - Default PS1 quantization matrix & zig-zag tables (MdecInputStream)
 * - MPEG-1 / STR v2 & v3 / v3dc Huffman VLC tables (ZeroRunLengthAcLookup_STR & BitStreamUncompressor_STRv3)
 * - XA & SPU ADPCM K0/K1 prediction filters (K0K1Filter)
 * - CD-ROM XA Mode 2 EDC CRC-32 & Reed-Solomon P/Q parity tables (SectorErrorCorrection)
 */
public final class JpsxdecTables {

    private JpsxdecTables() {}

    public static final int END_OF_BLOCK_BITS = 0x2; // "10"
    public static final int END_OF_BLOCK_LEN = 2;

    public static final int STR_V2_EOF_BITS = 0x1FF; // "0111111111"
    public static final int STR_V3_EOF_BITS = 0x3FF; // "1111111111"
    public static final int STR_EOF_LEN = 10;

    /**
     * Hardware-accurate PS1 MDEC 8x8 cosine matrix from jpsxdec.psxvideo.mdec.idct.PsxMdecIDCT_double.
     */
    private static final double COS_SCALE = 65536.0;
    public static final double[] PSX_COSINE_MATRIX = {
        23170 / COS_SCALE,  23170 / COS_SCALE,  23170 / COS_SCALE,  23170 / COS_SCALE,  23170 / COS_SCALE,  23170 / COS_SCALE,  23170 / COS_SCALE,  23170 / COS_SCALE,
        32138 / COS_SCALE,  27245 / COS_SCALE,  18204 / COS_SCALE,   6392 / COS_SCALE,  -6393 / COS_SCALE, -18205 / COS_SCALE, -27246 / COS_SCALE, -32139 / COS_SCALE,
        30273 / COS_SCALE,  12539 / COS_SCALE, -12540 / COS_SCALE, -30274 / COS_SCALE, -30274 / COS_SCALE, -12540 / COS_SCALE,  12539 / COS_SCALE,  30273 / COS_SCALE,
        27245 / COS_SCALE,  -6393 / COS_SCALE, -32139 / COS_SCALE, -18205 / COS_SCALE,  18204 / COS_SCALE,  32138 / COS_SCALE,   6392 / COS_SCALE, -27246 / COS_SCALE,
        23170 / COS_SCALE, -23171 / COS_SCALE, -23171 / COS_SCALE,  23170 / COS_SCALE,  23170 / COS_SCALE, -23171 / COS_SCALE, -23171 / COS_SCALE,  23170 / COS_SCALE,
        18204 / COS_SCALE, -32139 / COS_SCALE,   6392 / COS_SCALE,  27245 / COS_SCALE, -27246 / COS_SCALE,  -6393 / COS_SCALE,  32138 / COS_SCALE, -18205 / COS_SCALE,
        12539 / COS_SCALE, -30274 / COS_SCALE,  30273 / COS_SCALE, -12540 / COS_SCALE, -12540 / COS_SCALE,  30273 / COS_SCALE, -30274 / COS_SCALE,  12539 / COS_SCALE,
         6392 / COS_SCALE, -18205 / COS_SCALE,  27245 / COS_SCALE, -32139 / COS_SCALE,  32138 / COS_SCALE, -27246 / COS_SCALE,  18204 / COS_SCALE,  -6393 / COS_SCALE,
    };

    /**
     * Standard PS1 MDEC quantization matrix (jpsxdec.psxvideo.mdec.MdecInputStream).
     */
    public static final int[] PSX_DEFAULT_QUANT_MATRIX = {
         2, 16, 19, 22, 26, 27, 29, 34,
        16, 16, 22, 24, 27, 29, 34, 37,
        19, 22, 26, 27, 29, 34, 34, 38,
        22, 22, 26, 27, 29, 34, 37, 40,
        22, 26, 27, 29, 32, 35, 40, 48,
        26, 27, 29, 32, 35, 40, 48, 58,
        26, 27, 29, 34, 38, 46, 56, 69,
        27, 29, 35, 38, 46, 56, 69, 83
    };

    /**
     * Reverse zig-zag scan indices (jpsxdec.psxvideo.mdec.MdecInputStream.REVERSE_ZIG_ZAG_LOOKUP_LIST).
     */
    public static final int[] REVERSE_ZIG_ZAG = {
         0,  1,  8, 16,  9,  2,  3, 10,
        17, 24, 32, 25, 18, 11,  4,  5,
        12, 19, 26, 33, 40, 48, 41, 34,
        27, 20, 13,  6,  7, 14, 21, 28,
        35, 42, 49, 56, 57, 50, 43, 36,
        29, 22, 15, 23, 30, 37, 44, 51,
        58, 59, 52, 45, 38, 31, 39, 46,
        53, 60, 61, 54, 47, 55, 62, 63
    };

    // Packing format for Huffman lookup: bits [31..24] = bit length (1..22), bits [23..0] = bit pattern
    public static final int[] AC_HUFFMAN_TABLE = new int[65536];
    public static final int[] DC_CHROMA_HUFFMAN = new int[512]; // indexed by (delta & 0x1FF), -255..255
    public static final int[] DC_LUMA_HUFFMAN = new int[512];   // indexed by (delta & 0x1FF), -255..255
    public static final short[] COEFF_CLAMP_MAP = new short[65536];

    private static final int[][] AC_VLC_SPEC = {
        { 2, 0x3,    0,  1},
        { 3, 0x3,    1,  1},
        { 4, 0x4,    0,  2},
        { 4, 0x5,    2,  1},
        { 5, 0x05,   0,  3},
        { 5, 0x06,   4,  1},
        { 5, 0x07,   3,  1},
        { 6, 0x04,   7,  1},
        { 6, 0x05,   6,  1},
        { 6, 0x06,   1,  2},
        { 6, 0x07,   5,  1},
        { 7, 0x04,   2,  2},
        { 7, 0x05,   9,  1},
        { 7, 0x06,   0,  4},
        { 7, 0x07,   8,  1},
        { 8, 0x20,  13,  1},
        { 8, 0x21,   0,  6},
        { 8, 0x22,  12,  1},
        { 8, 0x23,  11,  1},
        { 8, 0x24,   3,  2},
        { 8, 0x25,   1,  3},
        { 8, 0x26,   0,  5},
        { 8, 0x27,  10,  1},
        {10, 0x008, 16,  1},
        {10, 0x009,  5,  2},
        {10, 0x00A,  0,  7},
        {10, 0x00B,  2,  3},
        {10, 0x00C,  1,  4},
        {10, 0x00D, 15,  1},
        {10, 0x00E, 14,  1},
        {10, 0x00F,  4,  2},
        {12, 0x010,  0, 11},
        {12, 0x011,  8,  2},
        {12, 0x012,  4,  3},
        {12, 0x013,  0, 10},
        {12, 0x014,  2,  4},
        {12, 0x015,  7,  2},
        {12, 0x016, 21,  1},
        {12, 0x017, 20,  1},
        {12, 0x018,  0,  9},
        {12, 0x019, 19,  1},
        {12, 0x01A, 18,  1},
        {12, 0x01B,  1,  5},
        {12, 0x01C,  3,  3},
        {12, 0x01D,  0,  8},
        {12, 0x01E,  6,  2},
        {12, 0x01F, 17,  1},
        {13, 0x0010, 10,  2},
        {13, 0x0011,  9,  2},
        {13, 0x0012,  5,  3},
        {13, 0x0013,  3,  4},
        {13, 0x0014,  2,  5},
        {13, 0x0015,  1,  7},
        {13, 0x0016,  1,  6},
        {13, 0x0017,  0, 15},
        {13, 0x0018,  0, 14},
        {13, 0x0019,  0, 13},
        {13, 0x001A,  0, 12},
        {13, 0x001B, 26,  1},
        {13, 0x001C, 25,  1},
        {13, 0x001D, 24,  1},
        {13, 0x001E, 23,  1},
        {13, 0x001F, 22,  1},
        {14, 0x0010,  0, 31},
        {14, 0x0011,  0, 30},
        {14, 0x0012,  0, 29},
        {14, 0x0013,  0, 28},
        {14, 0x0014,  0, 27},
        {14, 0x0015,  0, 26},
        {14, 0x0016,  0, 25},
        {14, 0x0017,  0, 24},
        {14, 0x0018,  0, 23},
        {14, 0x0019,  0, 22},
        {14, 0x001A,  0, 21},
        {14, 0x001B,  0, 20},
        {14, 0x001C,  0, 19},
        {14, 0x001D,  0, 18},
        {14, 0x001E,  0, 17},
        {14, 0x001F,  0, 16},
        {15, 0x0010,  0, 40},
        {15, 0x0011,  0, 39},
        {15, 0x0012,  0, 38},
        {15, 0x0013,  0, 37},
        {15, 0x0014,  0, 36},
        {15, 0x0015,  0, 35},
        {15, 0x0016,  0, 34},
        {15, 0x0017,  0, 33},
        {15, 0x0018,  0, 32},
        {15, 0x0019,  1, 14},
        {15, 0x001A,  1, 13},
        {15, 0x001B,  1, 12},
        {15, 0x001C,  1, 11},
        {15, 0x001D,  1, 10},
        {15, 0x001E,  1,  9},
        {15, 0x001F,  1,  8},
        {16, 0x0010,  1, 18},
        {16, 0x0011,  1, 17},
        {16, 0x0012,  1, 16},
        {16, 0x0013,  1, 15},
        {16, 0x0014,  6,  3},
        {16, 0x0015, 16,  2},
        {16, 0x0016, 15,  2},
        {16, 0x0017, 14,  2},
        {16, 0x0018, 13,  2},
        {16, 0x0019, 12,  2},
        {16, 0x001A, 11,  2},
        {16, 0x001B, 31,  1},
        {16, 0x001C, 30,  1},
        {16, 0x001D, 29,  1},
        {16, 0x001E, 28,  1},
        {16, 0x001F, 27,  1},
    };

    // BitStreamUncompressor_STRv3 DC Chroma table: {vlcLen, vlcBits, diffBitLen}
    private static final int[][] DC_CHROMA_SPEC = {
        {2, 0x00, 0}, // 00
        {2, 0x01, 1}, // 01
        {2, 0x02, 2}, // 10
        {3, 0x06, 3}, // 110
        {4, 0x0E, 4}, // 1110
        {5, 0x1E, 5}, // 11110
        {6, 0x3E, 6}, // 111110
        {7, 0x7E, 7}, // 1111110
        {8, 0xFE, 8}, // 11111110
    };

    // BitStreamUncompressor_STRv3 DC Luma table: {vlcLen, vlcBits, diffBitLen}
    private static final int[][] DC_LUMA_SPEC = {
        {3, 0x04, 0}, // 100
        {2, 0x00, 1}, // 00
        {2, 0x01, 2}, // 01
        {3, 0x05, 3}, // 101
        {3, 0x06, 4}, // 110
        {4, 0x0E, 5}, // 1110
        {5, 0x1E, 6}, // 11110
        {6, 0x3E, 7}, // 111110
        {7, 0x7E, 8}, // 1111110
    };

    static {
        // Default escape code: 6-bit '000001' + 16-bit MDEC (run<<10 | ac) = 22 bits
        for (int i = 0; i <= 0xFFFF; i++) {
            AC_HUFFMAN_TABLE[i] = (22 << 24) | (0x1 << 16) | i;

            short c = (short) i;
            if (c < -0x200) {
                c = -0x200;
            } else if (c > 0x1FE) {
                c = 0x1FE; // avoid 0x1FF EOD marker collision
            }
            COEFF_CLAMP_MAP[i] = c;
        }

        // Fill MPEG-1 AC VLC entries (with trailing sign bit: 0 = positive, 1 = negative)
        for (int[] entry : AC_VLC_SPEC) {
            int bits = entry[0] + 1;
            int baseVal = entry[1];
            int run = entry[2];
            int level = entry[3];

            int posKey = (run << 10) | (level & 0x3FF);
            int negKey = (run << 10) | ((-level) & 0x3FF);

            AC_HUFFMAN_TABLE[posKey] = (bits << 24) | (baseVal << 1);
            AC_HUFFMAN_TABLE[negKey] = (bits << 24) | (baseVal << 1) | 1;
        }

        populateDcTable(DC_CHROMA_SPEC, DC_CHROMA_HUFFMAN);
        populateDcTable(DC_LUMA_SPEC, DC_LUMA_HUFFMAN);
    }

    private static void populateDcTable(int[][] spec, int[] out) {
        for (int[] entry : spec) {
            int vlcLen = entry[0];
            int vlcBits = entry[1];
            int diffBits = entry[2];
            if (diffBits == 0) {
                out[0] = (vlcLen << 24) | vlcBits;
            } else {
                int minPos = 1 << (diffBits - 1);
                int maxPos = (1 << diffBits) - 1;
                int negMin = -maxPos;
                int totalLen = vlcLen + diffBits;
                for (int d = minPos; d <= maxPos; d++) {
                    int posCode = (vlcBits << diffBits) | d;
                    out[d & 0x1FF] = (totalLen << 24) | posCode;

                    int negD = -d;
                    int negPayload = negD - negMin;
                    int negCode = (vlcBits << diffBits) | negPayload;
                    out[negD & 0x1FF] = (totalLen << 24) | negCode;
                }
            }
        }
    }

    // ADPCM K0/K1 filter tables from jpsxdec.adpcm.K0K1Filter
    public static final double[] XA_K0 = { 0.0, 0.9375, 1.796875, 1.53125 };
    public static final double[] XA_K1 = { 0.0, 0.0,    -0.8125, -0.859375 };

    public static final double[] SPU_K0 = { 0.0, 0.9375, 1.796875, 1.53125,  1.90625 };
    public static final double[] SPU_K1 = { 0.0, 0.0,    -0.8125, -0.859375, -0.9375 };

    // CD-XA EDC CRC-32 & Reed-Solomon tables from jpsxdec.cdreaders.SectorErrorCorrection
    public static final int[] EDC_CRC_TABLE = {
        0x00000000, 0x90910101, 0x91210201, 0x01B00300, 0x92410401, 0x02D00500, 0x03600600, 0x93F10701,
        0x94810801, 0x04100900, 0x05A00A00, 0x95310B01, 0x06C00C00, 0x96510D01, 0x97E10E01, 0x07700F00,
        0x99011001, 0x09901100, 0x08201200, 0x98B11301, 0x0B401400, 0x9BD11501, 0x9A611601, 0x0AF01700,
        0x0D801800, 0x9D111901, 0x9CA11A01, 0x0C301B00, 0x9FC11C01, 0x0F501D00, 0x0EE01E00, 0x9E711F01,
        0x82012001, 0x12902100, 0x13202200, 0x83B12301, 0x10402400, 0x80D12501, 0x81612601, 0x11F02700,
        0x16802800, 0x86112901, 0x87A12A01, 0x17302B00, 0x84C12C01, 0x14502D00, 0x15E02E00, 0x85712F01,
        0x1B003000, 0x8B913101, 0x8A213201, 0x1AB03300, 0x89413401, 0x19D03500, 0x18603600, 0x88F13701,
        0x8F813801, 0x1F103900, 0x1EA03A00, 0x8E313B01, 0x1DC03C00, 0x8D513D01, 0x8CE13E01, 0x1C703F00,
        0xB4014001, 0x24904100, 0x25204200, 0xB5B14301, 0x26404400, 0xB6D14501, 0xB7614601, 0x27F04700,
        0x20804800, 0xB0114901, 0xB1A14A01, 0x21304B00, 0xB2C14C01, 0x22504D00, 0x23E04E00, 0xB3714F01,
        0x2D005000, 0xBD915101, 0xBC215201, 0x2CB05300, 0xBF415401, 0x2FD05500, 0x2E605600, 0xBEF15701,
        0xB9815801, 0x29105900, 0x28A05A00, 0xB8315B01, 0x2BC05C00, 0xBB515D01, 0xBAE15E01, 0x2A705F00,
        0x36006000, 0xA6916101, 0xA7216201, 0x37B06300, 0xA4416401, 0x34D06500, 0x35606600, 0xA5F16701,
        0xA2816801, 0x32106900, 0x33A06A00, 0xA3316B01, 0x30C06C00, 0xA0516D01, 0xA1E16E01, 0x31706F00,
        0xAF017001, 0x3F907100, 0x3E207200, 0xAEB17301, 0x3D407400, 0xADD17501, 0xAC617601, 0x3CF07700,
        0x3B807800, 0xAB117901, 0xAAA17A01, 0x3A307B00, 0xA9C17C01, 0x39507D00, 0x38E07E00, 0xA8717F01,
        0xD8018001, 0x48908100, 0x49208200, 0xD9B18301, 0x4A408400, 0xDAD18501, 0xDB618601, 0x4BF08700,
        0x4C808800, 0xDC118901, 0xDDA18A01, 0x4D308B00, 0xDEC18C01, 0x4E508D00, 0x4FE08E00, 0xDF718F01,
        0x41009000, 0xD1919101, 0xD0219201, 0x40B09300, 0xD3419401, 0x43D09500, 0x42609600, 0xD2F19701,
        0xD5819801, 0x45109900, 0x44A09A00, 0xD4319B01, 0x47C09C00, 0xD7519D01, 0xD6E19E01, 0x46709F00,
        0x5A00A000, 0xCA91A101, 0xCB21A201, 0x5BB0A300, 0xC841A401, 0x58D0A500, 0x5960A600, 0xC9F1A701,
        0xCE81A801, 0x5E10A900, 0x5FA0AA00, 0xCF31AB01, 0x5CC0AC00, 0xCC51AD01, 0xCDE1AE01, 0x5D70AF00,
        0xC301B001, 0x5390B100, 0x5220B200, 0xC2B1B301, 0x5140B400, 0xC1D1B501, 0xC061B601, 0x50F0B700,
        0x5780B800, 0xC711B901, 0xC6A1BA01, 0x5630BB00, 0xC5C1BC01, 0x5550BD00, 0x54E0BE00, 0xC471BF01,
        0x6C00C000, 0xFC91C101, 0xFD21C201, 0x6DB0C300, 0xFE41C401, 0x6ED0C500, 0x6F60C600, 0xFFF1C701,
        0xF881C801, 0x6810C900, 0x69A0CA00, 0xF931CB01, 0x6AC0CC00, 0xFA51CD01, 0xFBE1CE01, 0x6B70CF00,
        0xF501D001, 0x6590D100, 0x6420D200, 0xF4B1D301, 0x6740D400, 0xF7D1D501, 0xF661D601, 0x66F0D700,
        0x6180D800, 0xF111D901, 0xF0A1DA01, 0x6030DB00, 0xF3C1DC01, 0x6350DD00, 0x62E0DE00, 0xF271DF01,
        0xEE01E001, 0x7E90E100, 0x7F20E200, 0xEFB1E301, 0x7C40E400, 0xECD1E501, 0xED61E601, 0x7DF0E700,
        0x7A80E800, 0xEA11E901, 0xEBA1EA01, 0x7B30EB00, 0xE8C1EC01, 0x7850ED00, 0x79E0EE00, 0xE971EF01,
        0x7700F000, 0xE791F101, 0xE621F201, 0x76B0F300, 0xE541F401, 0x75D0F500, 0x7460F600, 0xE4F1F701,
        0xE381F801, 0x7310F900, 0x72A0FA00, 0xE231FB01, 0x71C0FC00, 0xE151FD01, 0xE0E1FE01, 0x7070FF00,
    };

    public static final short[] RS_L12_LOG = {
          0,   0,   1,  25,   2,  50,  26, 198,   3, 223,  51, 238,  27, 104, 199,  75,
          4, 100, 224,  14,  52, 141, 239, 129,  28, 193, 105, 248, 200,   8,  76, 113,
          5, 138, 101,  47, 225,  36,  15,  33,  53, 147, 142, 218, 240,  18, 130,  69,
         29, 181, 194, 125, 106,  39, 249, 185, 201, 154,   9, 120,  77, 228, 114, 166,
          6, 191, 139,  98, 102, 221,  48, 253, 226, 152,  37, 179,  16, 145,  34, 136,
         54, 208, 148, 206, 143, 150, 219, 189, 241, 210,  19,  92, 131,  56,  70,  64,
         30,  66, 182, 163, 195,  72, 126, 110, 107,  58,  40,  84, 250, 133, 186,  61,
        202,  94, 155, 159,  10,  21, 121,  43,  78, 212, 229, 172, 115, 243, 167,  87,
          7, 112, 192, 247, 140, 128,  99,  13, 103,  74, 222, 237,  49, 197, 254,  24,
        227, 165, 153, 119,  38, 184, 180, 124,  17,  68, 146, 217,  35,  32, 137,  46,
         55,  63, 209,  91, 149, 188, 207, 205, 144, 135, 151, 178, 220, 252, 190,  97,
        242,  86, 211, 171,  20,  42,  93, 158, 132,  60,  57,  83,  71, 109,  65, 162,
         31,  45,  67, 216, 183, 123, 164, 118, 196,  23,  73, 236, 127,  12, 111, 246,
        108, 161,  59,  82,  41, 157,  85, 170, 251,  96, 134, 177, 187, 204,  62,  90,
        203,  89,  95, 176, 156, 169, 160,  81,  11, 245,  22, 235, 122, 117,  44, 215,
         79, 174, 213, 233, 230, 231, 173, 232, 116, 214, 244, 234, 168,  80,  88, 175,
    };

    public static final short[] RS_L12_ALOG = {
          1,   2,   4,   8,  16,  32,  64, 128,  29,  58, 116, 232, 205, 135,  19,  38,
         76, 152,  45,  90, 180, 117, 234, 201, 143,   3,   6,  12,  24,  48,  96, 192,
        157,  39,  78, 156,  37,  74, 148,  53, 106, 212, 181, 119, 238, 193, 159,  35,
         70, 140,   5,  10,  20,  40,  80, 160,  93, 186, 105, 210, 185, 111, 222, 161,
         95, 190,  97, 194, 153,  47,  94, 188, 101, 202, 137,  15,  30,  60, 120, 240,
        253, 231, 211, 187, 107, 214, 177, 127, 254, 225, 223, 163,  91, 182, 113, 226,
        217, 175,  67, 134,  17,  34,  68, 136,  13,  26,  52, 104, 208, 189, 103, 206,
        129,  31,  62, 124, 248, 237, 199, 147,  59, 118, 236, 197, 151,  51, 102, 204,
        133,  23,  46,  92, 184, 109, 218, 169,  79, 158,  33,  66, 132,  21,  42,  84,
        168,  77, 154,  41,  82, 164,  85, 170,  73, 146,  57, 114, 228, 213, 183, 115,
        230, 209, 191,  99, 198, 145,  63, 126, 252, 229, 215, 179, 123, 246, 241, 255,
        227, 219, 171,  75, 150,  49,  98, 196, 149,  55, 110, 220, 165,  87, 174,  65,
        130,  25,  50, 100, 200, 141,   7,  14,  28,  56, 112, 224, 221, 167,  83, 166,
         81, 162,  89, 178, 121, 242, 249, 239, 195, 155,  43,  86, 172,  69, 138,   9,
         18,  36,  72, 144,  61, 122, 244, 245, 247, 243, 251, 235, 203, 139,  11,  22,
         44,  88, 176, 125, 250, 233, 207, 131,  27,  54, 108, 216, 173,  71, 142,
    };

    public static final short[][] RS_DQ = {
        {190, 96,250,132,59, 81,159,154,200,  7,111,245,10,20, 41,156,168, 79,173,231,229,171,210,240,17, 67,215, 43,120,  8,199, 74,102,220,251, 95,175, 87,166,113, 75,198,25},
        { 97,251,133, 60,82,160,155,201,  8,112,246, 11,21,42,157,169, 80,174,232,230,172,211,241, 18,68,216, 44,121,  9,200, 75,103,221,252, 96,176, 88,167,114, 76,199, 26, 1}
    };

    public static final short[][] RS_DP = {
        {231,229,171,210,240,17, 67,215, 43,120,  8,199, 74,102,220,251, 95,175, 87,166,113, 75,198,25},
        {230,172,211,241, 18,68,216, 44,121,  9,200, 75,103,221,252, 96,176, 88,167,114, 76,199, 26, 1}
    };
}
