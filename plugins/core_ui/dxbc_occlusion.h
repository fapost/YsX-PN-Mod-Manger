#pragma once

// Runtime SM5.0 DXBC pixel-shader patcher for GPU pixel-level camera occlusion dither (Option B).
// Targets ALL map#/basic# pixel shaders (both opaque forceEarlyDepthStencil G-buffer passes and
// Z-prepass/forward/alpha passes), clearing forceEarlyDepthStencil when needed and injecting an
// early-exit occlusion cone check in cb13[3] + arithmetic Bayer 4x4 discard using 6 fresh temp regs.
// Skips characters, water, minimap, shadow-only, post-process, and UI shaders.

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dxbc_occlusion {

inline constexpr uint32_t kOccScratchTemps = 6u;

// FXC-compiled ps_5_0 occlusion cone + Bayer 4x4 discard body (485 DWORDs, temps r0..r5).
// Uses cb0[56].xy (invViewportSize_g), cb6[0].x (scene_slot_index_g), t12 (scene_param_g, stride 816),
// cb13[0..2] (occlusion cone), and v0.xyz (SV_Position).
inline constexpr uint32_t kOccSnippetTokens[485] = {
    0x08000039u, 0x00100012u, 0x00000000u, 0x0020803Au, 0x0000000Du, 0x00000000u, 0x00004001u, 0x00000000u,
    0x0304001Fu, 0x0010000Au, 0x00000000u, 0x8C0000A7u, 0x80198302u, 0x00199983u, 0x00100012u, 0x00000000u,
    0x0020800Au, 0x00000006u, 0x00000000u, 0x00004001u, 0x0000004Cu, 0x00107006u, 0x0000000Cu, 0x8C0000A7u,
    0x80198302u, 0x00199983u, 0x00100022u, 0x00000000u, 0x0020800Au, 0x00000006u, 0x00000000u, 0x00004001u,
    0x0000005Cu, 0x00107006u, 0x0000000Cu, 0x8C0000A7u, 0x80198302u, 0x00199983u, 0x00100042u, 0x00000000u,
    0x0020800Au, 0x00000006u, 0x00000000u, 0x00004001u, 0x0000006Cu, 0x00107006u, 0x0000000Cu, 0x09000000u,
    0x00100072u, 0x00000001u, 0x00100246u, 0x00000000u, 0x80208246u, 0x00000041u, 0x0000000Du, 0x00000000u,
    0x07000010u, 0x00100082u, 0x00000000u, 0x00100246u, 0x00000001u, 0x00100246u, 0x00000001u, 0x07000031u,
    0x00100082u, 0x00000000u, 0x0010003Au, 0x00000000u, 0x00004001u, 0x41800000u, 0x0304001Fu, 0x0010003Au,
    0x00000000u, 0x8C0000A7u, 0x80198302u, 0x00199983u, 0x001000F2u, 0x00000001u, 0x0020800Au, 0x00000006u,
    0x00000000u, 0x00004001u, 0x00000140u, 0x00107E46u, 0x0000000Cu, 0x8C0000A7u, 0x80198302u, 0x00199983u,
    0x001000F2u, 0x00000002u, 0x0020800Au, 0x00000006u, 0x00000000u, 0x00004001u, 0x00000150u, 0x00107E46u,
    0x0000000Cu, 0x8C0000A7u, 0x80198302u, 0x00199983u, 0x001000F2u, 0x00000003u, 0x0020800Au, 0x00000006u,
    0x00000000u, 0x00004001u, 0x00000160u, 0x00107E46u, 0x0000000Cu, 0x8C0000A7u, 0x80198302u, 0x00199983u,
    0x001000F2u, 0x00000004u, 0x0020800Au, 0x00000006u, 0x00000000u, 0x00004001u, 0x00000170u, 0x00107E46u,
    0x0000000Cu, 0x08000038u, 0x00100032u, 0x00000005u, 0x00101046u, 0x00000000u, 0x00208046u, 0x00000000u,
    0x00000038u, 0x0F000032u, 0x00100032u, 0x00000005u, 0x00100046u, 0x00000005u, 0x00004002u, 0x40000000u,
    0xC0000000u, 0x00000000u, 0x00000000u, 0x00004002u, 0xBF800000u, 0x3F800000u, 0x00000000u, 0x00000000u,
    0x05000036u, 0x00100042u, 0x00000005u, 0x0010102Au, 0x00000000u, 0x05000036u, 0x00100082u, 0x00000005u,
    0x00004001u, 0x3F800000u, 0x07000011u, 0x00100012u, 0x00000001u, 0x00100E46u, 0x00000005u, 0x00100E46u,
    0x00000001u, 0x07000011u, 0x00100022u, 0x00000001u, 0x00100E46u, 0x00000005u, 0x00100E46u, 0x00000002u,
    0x07000011u, 0x00100042u, 0x00000001u, 0x00100E46u, 0x00000005u, 0x00100E46u, 0x00000003u, 0x07000011u,
    0x00100082u, 0x00000000u, 0x00100E46u, 0x00000005u, 0x00100E46u, 0x00000004u, 0x0700000Eu, 0x00100072u,
    0x00000001u, 0x00100246u, 0x00000001u, 0x00100FF6u, 0x00000000u, 0x08000000u, 0x00100072u, 0x00000000u,
    0x80100246u, 0x00000041u, 0x00000000u, 0x00100246u, 0x00000001u, 0x08000010u, 0x00100082u, 0x00000000u,
    0x00100246u, 0x00000000u, 0x00208246u, 0x0000000Du, 0x00000001u, 0x07000031u, 0x00100012u, 0x00000001u,
    0x00004001u, 0x3D4CCCCDu, 0x0010003Au, 0x00000000u, 0x08000031u, 0x00100042u, 0x00000001u, 0x0010003Au,
    0x00000000u, 0x0020803Au, 0x0000000Du, 0x00000001u, 0x07000001u, 0x00100012u, 0x00000001u, 0x0010002Au,
    0x00000001u, 0x0010000Au, 0x00000001u, 0x08000031u, 0x00100042u, 0x00000001u, 0x0020802Au, 0x0000000Du,
    0x00000002u, 0x0010001Au, 0x00000001u, 0x07000001u, 0x00100012u, 0x00000001u, 0x0010002Au, 0x00000001u,
    0x0010000Au, 0x00000001u, 0x0B000032u, 0x00100072u, 0x00000000u, 0x80208246u, 0x00000041u, 0x0000000Du,
    0x00000001u, 0x00100FF6u, 0x00000000u, 0x00100246u, 0x00000000u, 0x07000010u, 0x00100012u, 0x00000000u,
    0x00100246u, 0x00000000u, 0x00100246u, 0x00000000u, 0x0500004Bu, 0x00100012u, 0x00000000u, 0x0010000Au,
    0x00000000u, 0x0B000032u, 0x00100022u, 0x00000000u, 0x0020801Au, 0x0000000Du, 0x00000002u, 0x0010003Au,
    0x00000000u, 0x0020800Au, 0x0000000Du, 0x00000002u, 0x07000034u, 0x00100022u, 0x00000000u, 0x0010001Au,
    0x00000000u, 0x00004001u, 0x3E4CCCCDu, 0x0700000Eu, 0x00100012u, 0x00000000u, 0x0010000Au, 0x00000000u,
    0x0010001Au, 0x00000000u, 0x07000000u, 0x00100012u, 0x00000000u, 0x0010000Au, 0x00000000u, 0x00004001u,
    0xBF266666u, 0x08000000u, 0x00100022u, 0x00000000u, 0x0020803Au, 0x0000000Du, 0x00000001u, 0x00004001u,
    0xBEE66666u, 0x08000000u, 0x00100022u, 0x00000000u, 0x8010001Au, 0x00000041u, 0x00000000u, 0x0010003Au,
    0x00000000u, 0x0A002038u, 0x00100032u, 0x00000000u, 0x00100046u, 0x00000000u, 0x00004002u, 0x4036DB6Eu,
    0x400E38E3u, 0x00000000u, 0x00000000u, 0x09000000u, 0x00100042u, 0x00000000u, 0x0010001Au, 0x00000001u,
    0x8020802Au, 0x00000041u, 0x0000000Du, 0x00000002u, 0x0A002032u, 0x00100042u, 0x00000000u, 0x8010002Au,
    0x00000041u, 0x00000000u, 0x00004001u, 0x4036DB6Eu, 0x00004001u, 0x3F800000u, 0x07000034u, 0x00100012u,
    0x00000000u, 0x0010001Au, 0x00000000u, 0x0010000Au, 0x00000000u, 0x07000034u, 0x00100012u, 0x00000000u,
    0x0010002Au, 0x00000000u, 0x0010000Au, 0x00000000u, 0x09000000u, 0x00100022u, 0x00000000u, 0x8020803Au,
    0x00000041u, 0x0000000Du, 0x00000002u, 0x00004001u, 0x3F800000u, 0x0A000032u, 0x00100012u, 0x00000000u,
    0x0010000Au, 0x00000000u, 0x0010001Au, 0x00000000u, 0x0020803Au, 0x0000000Du, 0x00000002u, 0x0500001Cu,
    0x001000F2u, 0x00000002u, 0x00101446u, 0x00000000u, 0x0A000001u, 0x001000F2u, 0x00000003u, 0x00100E46u,
    0x00000002u, 0x00004002u, 0x00000003u, 0x00000003u, 0x00000001u, 0x00000001u, 0x0900008Au, 0x00100022u,
    0x00000000u, 0x00004001u, 0x00000001u, 0x00004001u, 0x00000001u, 0x0010003Au, 0x00000002u, 0x07000057u,
    0x001000C2u, 0x00000000u, 0x001007F6u, 0x00000003u, 0x001002A6u, 0x00000003u, 0x0B00008Cu, 0x00100022u,
    0x00000001u, 0x00004001u, 0x00000001u, 0x00004001u, 0x00000002u, 0x0010003Au, 0x00000002u, 0x00004001u,
    0x00000000u, 0x09000023u, 0x00100042u, 0x00000000u, 0x0010002Au, 0x00000000u, 0x00004001u, 0x00000008u,
    0x0010001Au, 0x00000001u, 0x07000001u, 0x00100082u, 0x00000000u, 0x0010003Au, 0x00000000u, 0x00004001u,
    0x00000002u, 0x0700001Eu, 0x00100042u, 0x00000000u, 0x0010002Au, 0x00000000u, 0x0010003Au, 0x00000000u,
    0x0700001Eu, 0x00100022u, 0x00000000u, 0x0010002Au, 0x00000000u, 0x0010001Au, 0x00000000u, 0x05000056u,
    0x00100022u, 0x00000000u, 0x0010001Au, 0x00000000u, 0x07000000u, 0x00100022u, 0x00000000u, 0x0010001Au,
    0x00000000u, 0x00004001u, 0x3F000000u, 0x07000038u, 0x00100022u, 0x00000000u, 0x0010001Au, 0x00000000u,
    0x00004001u, 0x3D800000u, 0x07000031u, 0x00100012u, 0x00000000u, 0x0010000Au, 0x00000000u, 0x0010001Au,
    0x00000000u, 0x07000001u, 0x00100012u, 0x00000000u, 0x0010000Au, 0x00000000u, 0x0010000Au, 0x00000001u,
    0x0304000Du, 0x0010000Au, 0x00000000u, 0x01000015u, 0x01000015u
};

// Exact DWORD indices inside kOccSnippetTokens holding temp register numbers (0..5) to shift by +orig_temps.
inline constexpr uint16_t kOccTempOffsets[125] = {
      2u,  10u,  15u,  27u,  39u,  49u,  51u,  58u,  60u,  62u,  65u,  67u,  72u,  77u,  89u, 101u,
    113u, 123u, 131u, 133u, 146u, 151u, 156u, 158u, 160u, 163u, 165u, 167u, 170u, 172u, 174u, 177u,
    179u, 181u, 184u, 186u, 188u, 191u, 194u, 196u, 199u, 201u, 207u, 211u, 214u, 216u, 222u, 224u,
    226u, 229u, 234u, 237u, 239u, 241u, 244u, 250u, 252u, 255u, 257u, 259u, 262u, 264u, 267u, 272u,
    278u, 280u, 285u, 287u, 289u, 292u, 294u, 299u, 307u, 310u, 312u, 315u, 317u, 325u, 327u, 334u,
    337u, 344u, 346u, 348u, 351u, 353u, 355u, 358u, 367u, 369u, 371u, 377u, 382u, 384u, 392u, 398u,
    401u, 403u, 405u, 408u, 414u, 419u, 421u, 425u, 428u, 430u, 435u, 437u, 439u, 442u, 444u, 446u,
    449u, 451u, 454u, 456u, 461u, 463u, 468u, 470u, 472u, 475u, 477u, 479u, 482u
};

// Non-overlapping chara_*/water/other DXBC MD5 digests (header bytes [4..19]) that share minimal
// cb0+cb6+t12+t23 RDEF with map# Z-prepass; excluded so characters/water never fade.
inline constexpr uint32_t kExcludedNonMapDigests[22][4] = {
    {0xD720160Cu, 0x4350913Au, 0x4636B077u, 0x905FBC84u}, // chara_cloth#0142a401#ssaa.fxo (108)
    {0xEB9AC60Cu, 0xBD4AA942u, 0x0A81B2C8u, 0xAE692863u}, // chara_eye#246b4bf6#ssaa.fxo (6)
    {0x7A324A0Fu, 0x8B1EA067u, 0xDEB0617Au, 0xD8087FE2u}, // chara_eye#ea1c18d6#ssaa.fxo (1)
    {0xF5A2E81Du, 0xFF362ADCu, 0x78F47670u, 0x45503696u}, // water#00c13993#ssaa.fxo (2)
    {0xE4E1B02Bu, 0x752AAF36u, 0x31AE5B30u, 0x1EC1BF56u}, // chara_skin#02e2b452.fxo (36)
    {0xB69A7435u, 0x5D61A02Du, 0xFD747D80u, 0x8266928Cu}, // chara_cloth#0394fd6d#ssaa.fxo (103)
    {0xF778A743u, 0x1E79856Fu, 0x0D74162Fu, 0x8271115Eu}, // chara_cloth#0394fd6d.fxo (103)
    {0x6C6ABA59u, 0xBE3F15C4u, 0x38E87FE9u, 0x93AFCA6Au}, // chara_eye#31da21fd#ssaa.fxo (7)
    {0x70219B5Fu, 0x0E9729CDu, 0x00F90C19u, 0x5E3CA53Cu}, // water#093727ee#ssaa.fxo (24)
    {0x299BA360u, 0x52EE5CA2u, 0x5175877Eu, 0x8B21D4C8u}, // chara_eye#ea1c18d6.fxo (1)
    {0x80BB4964u, 0x9CF397F1u, 0x2A8AF670u, 0xBC92F181u}, // chara_cloth#ef679bef#ssaa.fxo (1)
    {0xF4224F6Bu, 0x7299AC10u, 0x6ACEF41Fu, 0x231FF0B4u}, // chara_skin#02e2b452#ssaa.fxo (36)
    {0x2A981875u, 0x5CBD6FE5u, 0x4DDF0993u, 0x4E46C99Du}, // chara_eye#9b199abb.fxo (1)
    {0x74FC9A80u, 0x9C58646Bu, 0x405C8143u, 0x276CEE1Au}, // chara_cloth#0142a401.fxo (108)
    {0xEFB42C86u, 0x0868B352u, 0x3C528FECu, 0x7AB48860u}, // chara_skin#01292ae8.fxo (38)
    {0x74ED5199u, 0x9971DB21u, 0x656322AFu, 0x3098315Au}, // chara_skin#01292ae8#ssaa.fxo (38)
    {0x339FEE9Bu, 0x2FFACC72u, 0xAD1F2D81u, 0x4B685A6Cu}, // chara_eye#31da21fd.fxo (7)
    {0xD4A6059Fu, 0xA6B08038u, 0xE0C63199u, 0x1B795203u}, // water#119e7a6a#ssaa.fxo (32)
    {0xC91748A4u, 0x3FDB0474u, 0x3324345Au, 0xD6A48F50u}, // water#082e9b47#ssaa.fxo (4)
    {0xE3824BA6u, 0xDCF2D2C2u, 0x0CBB1A1Au, 0xF87DC556u}, // chara_cloth#ef679bef.fxo (1)
    {0xBC57EFB9u, 0x8A964082u, 0xF9870450u, 0x482127BCu}, // chara_eye#246b4bf6.fxo (6)
    {0x488241E6u, 0x3CE96DAEu, 0xA3AE8815u, 0x62345F87u}, // chara_eye#9b199abb#ssaa.fxo (1)
};

inline uint32_t ReadU32(const uint8_t* p) {
    uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}

inline void WriteU32(uint8_t* p, uint32_t v) {
    std::memcpy(p, &v, sizeof(v));
}

inline uint32_t RotL32(uint32_t x, uint32_t c) {
    return (x << c) | (x >> (32u - c));
}

inline void Md5Compress(uint32_t state[4], const uint8_t block[64]) {
    static constexpr uint32_t kT[64] = {
        0xD76AA478u, 0xE8C7B756u, 0x242070DBu, 0xC1BDCEEEu, 0xF57C0FAFu, 0x4787C62Au, 0xA8304613u, 0xFD469501u,
        0x698098D8u, 0x8B44F7AFu, 0xFFFF5BB1u, 0x895CD7BEu, 0x6B901122u, 0xFD987193u, 0xA679438Eu, 0x49B40821u,
        0xF61E2562u, 0xC040B340u, 0x265E5A51u, 0xE9B6C7AAu, 0xD62F105Du, 0x02441453u, 0xD8A1E681u, 0xE7D3FBC8u,
        0x21E1CDE6u, 0xC33707D6u, 0xF4D50D87u, 0x455A14EDu, 0xA9E3E905u, 0xFCEFA3F8u, 0x676F02D9u, 0x8D2A4C8Au,
        0xFFFA3942u, 0x8771F681u, 0x6D9D6122u, 0xFDE5380Cu, 0xA4BEEA44u, 0x4BDECFA9u, 0xF6BB4B60u, 0xBEBFBC70u,
        0x289B7EC6u, 0xEAA127FAu, 0xD4EF3085u, 0x04881D05u, 0xD9D4D039u, 0xE6DB99E5u, 0x1FA27CF8u, 0xC4AC5665u,
        0xF4292244u, 0x432AFF97u, 0xAB9423A7u, 0xFC93A039u, 0x655B59C3u, 0x8F0CCC92u, 0xFFEFF47Du, 0x85845DD1u,
        0x6FA87E4Fu, 0xFE2CE6E0u, 0xA3014314u, 0x4E0811A1u, 0xF7537E82u, 0xBD3AF235u, 0x2AD7D2BBu, 0xEB86D391u
    };
    static constexpr uint8_t kS[64] = {
        7,12,17,22, 7,12,17,22, 7,12,17,22, 7,12,17,22,
        5, 9,14,20, 5, 9,14,20, 5, 9,14,20, 5, 9,14,20,
        4,11,16,23, 4,11,16,23, 4,11,16,23, 4,11,16,23,
        6,10,15,21, 6,10,15,21, 6,10,15,21, 6,10,15,21
    };
    uint32_t m[16];
    std::memcpy(m, block, sizeof(m));
    uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
    for (uint32_t i = 0; i < 64u; ++i) {
        uint32_t f = 0, g = 0;
        if (i < 16u)      { f = (b & c) | ((~b) & d); g = i; }
        else if (i < 32u) { f = (d & b) | ((~d) & c); g = (5u * i + 1u) & 15u; }
        else if (i < 48u) { f = b ^ c ^ d;            g = (3u * i + 5u) & 15u; }
        else              { f = c ^ (b | (~d));       g = (7u * i) & 15u; }
        const uint32_t tmp = a + f + kT[i] + m[g];
        a = d; d = c; c = b;
        b = b + RotL32(tmp, kS[i]);
    }
    state[0] += a; state[1] += b; state[2] += c; state[3] += d;
}

// Microsoft DXBC modified MD5 checksum over bytes [20..size).
inline void ComputeDxbcChecksum(const uint8_t* blob, size_t size, uint8_t out_hash[16]) {
    uint32_t st[4] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u};
    if (!blob || size < 20u) {
        std::memset(out_hash, 0, 16);
        return;
    }
    const uint8_t* msg = blob + 20u;
    const uint32_t n = static_cast<uint32_t>(size - 20u);
    const uint32_t full = n & ~63u;
    for (uint32_t off = 0; off < full; off += 64u) {
        Md5Compress(st, msg + off);
    }
    const uint32_t rem = n - full;
    uint8_t tail[64]{};
    if (rem >= 56u) {
        std::memcpy(tail, msg + full, rem);
        tail[rem] = 0x80u;
        Md5Compress(st, tail);
        uint8_t tail2[64]{};
        WriteU32(tail2 + 0u, n * 8u);
        WriteU32(tail2 + 60u, (n << 1u) | 1u);
        Md5Compress(st, tail2);
    } else {
        WriteU32(tail + 0u, n * 8u);
        if (rem > 0u) std::memcpy(tail + 4u, msg + full, rem);
        tail[4u + rem] = 0x80u;
        WriteU32(tail + 60u, (n << 1u) | 1u);
        Md5Compress(st, tail);
    }
    std::memcpy(out_hash, st, 16);
}

inline bool IsShexDeclOpcode(uint32_t op) {
    return op == 0x35u || (op >= 0x58u && op <= 0x6Au) || (op >= 0x93u && op <= 0xA4u);
}

inline uint32_t ShexInstrLen(const uint32_t* toks, size_t count, size_t idx) {
    if (idx >= count) return 0u;
    const uint32_t op = toks[idx] & 0x7FFu;
    if (op == 0x35u) { // D3D10_SB_OPCODE_CUSTOMDATA (e.g. dcl_immediateConstantBuffer)
        return (idx + 1u < count) ? toks[idx + 1u] : 0u;
    }
    return (toks[idx] >> 24u) & 0x7Fu;
}

inline bool IsExcludedNonMapDigest(const uint8_t* dxbc_header) {
    uint32_t d[4];
    std::memcpy(d, dxbc_header + 4u, sizeof(d));
    for (const auto& ex : kExcludedNonMapDigests) {
        if (d[0] == ex[0] && d[1] == ex[1] && d[2] == ex[2] && d[3] == ex[3]) return true;
    }
    return false;
}

inline bool MatchRdefTarget(const uint8_t* rdef, uint32_t rdef_sz) {
    if (!rdef || rdef_sz < 28u) return false;
    const uint32_t rb_cnt = ReadU32(rdef + 8u);
    const uint32_t rb_off = ReadU32(rdef + 12u);
    if (rb_cnt == 0u || rb_cnt > 256u || rb_off >= rdef_sz) return false;
    if (static_cast<uint64_t>(rb_off) + static_cast<uint64_t>(rb_cnt) * 32u > rdef_sz) return false;

    bool has_cb0 = false, has_cb6 = false, has_t12 = false, has_t23 = false, has_map_mat = false;
    for (uint32_t i = 0; i < rb_cnt; ++i) {
        const uint8_t* e = rdef + rb_off + i * 32u;
        const uint32_t name_off = ReadU32(e + 0u);
        const uint32_t res_type = ReadU32(e + 4u);
        const uint32_t bind_pt  = ReadU32(e + 20u);
        if (res_type == 0u && bind_pt == 13u) return false; // cb13 already occupied
        if (name_off >= rdef_sz) continue;
        const char* name = reinterpret_cast<const char*>(rdef + name_off);
        const size_t max_len = rdef_sz - name_off;
        auto eq = [&](const char* s) {
            const size_t l = std::strlen(s);
            return l < max_len && std::memcmp(name, s, l + 1u) == 0;
        };
        if (eq("cb_chara_material") || eq("cb_water_material") || eq("cb_minimap_local")) {
            return false;
        }
        if (res_type == 0u && bind_pt == 0u  && eq("cb_ysx_scene"))      has_cb0 = true;
        if (res_type == 0u && bind_pt == 6u  && eq("cb_ysx_scene_slot")) has_cb6 = true;
        if (res_type == 5u && bind_pt == 12u && eq("scene_param_g"))     has_t12 = true;
        if (res_type == 5u && bind_pt == 23u && eq("instances_g"))       has_t23 = true;
        if (res_type == 0u && (eq("cb_map_material") || eq("cb_basic_material"))) has_map_mat = true;
    }
    return has_cb0 && has_cb6 && has_t12 && (has_map_mat || has_t23);
}

// Returns true and populates out_dxbc if bytecode is a target map#/basic# PS (both opaque G-buffer
// and Z-prepass/forward/alpha passes). Clears forceEarlyDepthStencil so discard is valid in D3D11.
inline bool TryPatchPixelShader(const void* bytecode, size_t size, std::vector<uint8_t>& out_dxbc) {
    if (!bytecode || size < 36u || size > (16u << 20u)) return false;
    const auto* src = static_cast<const uint8_t*>(bytecode);
    if (std::memcmp(src, "DXBC", 4) != 0) return false;
    if (IsExcludedNonMapDigest(src)) return false;
    const uint32_t total_sz = ReadU32(src + 24u);
    const uint32_t chunk_cnt = ReadU32(src + 28u);
    if (total_sz > size || chunk_cnt == 0u || chunk_cnt > 32u) return false;
    if (32u + chunk_cnt * 4u > total_sz) return false;

    struct ChunkRef {
        uint32_t tag;
        uint32_t off;
        uint32_t sz;
    };
    ChunkRef chunks[32]{};
    int idx_rdef = -1, idx_isgn = -1, idx_shex = -1;
    for (uint32_t i = 0; i < chunk_cnt; ++i) {
        const uint32_t co = ReadU32(src + 32u + i * 4u);
        if (co + 8u > total_sz) return false;
        const uint32_t tag = ReadU32(src + co);
        const uint32_t csz = ReadU32(src + co + 4u);
        if (static_cast<uint64_t>(co) + 8u + csz > total_sz) return false;
        chunks[i] = {tag, co, csz};
        if (std::memcmp(src + co, "RDEF", 4) == 0) idx_rdef = static_cast<int>(i);
        else if (std::memcmp(src + co, "ISGN", 4) == 0) idx_isgn = static_cast<int>(i);
        else if (std::memcmp(src + co, "SHEX", 4) == 0 || std::memcmp(src + co, "SHDR", 4) == 0) idx_shex = static_cast<int>(i);
    }
    if (idx_rdef < 0 || idx_isgn < 0 || idx_shex < 0) return false;

    // 1. Check RDEF resource bindings (map#/basic# only, exclude chara/water/minimap)
    const uint8_t* rdef_p = src + chunks[idx_rdef].off + 8u;
    if (!MatchRdefTarget(rdef_p, chunks[idx_rdef].sz)) return false;

    // 2. Check ISGN has SV_Position at register v0
    const uint8_t* isgn_p = src + chunks[idx_isgn].off + 8u;
    const uint32_t isgn_sz = chunks[idx_isgn].sz;
    if (isgn_sz < 8u) return false;
    const uint32_t isgn_cnt = ReadU32(isgn_p);
    if (isgn_cnt == 0u || 8u + isgn_cnt * 24u > isgn_sz) return false;
    int isgn_pos_elem = -1;
    for (uint32_t i = 0; i < isgn_cnt; ++i) {
        const uint8_t* e = isgn_p + 8u + i * 24u;
        const uint32_t sv  = ReadU32(e + 8u);
        const uint32_t reg = ReadU32(e + 16u);
        if (sv == 1u && reg == 0u) {
            isgn_pos_elem = static_cast<int>(i);
            break;
        }
    }
    if (isgn_pos_elem < 0) return false;

    // 3. Parse SHEX header & declarations
    const uint8_t* shex_p = src + chunks[idx_shex].off + 8u;
    const uint32_t shex_sz = chunks[idx_shex].sz;
    if (shex_sz < 16u || (shex_sz & 3u) != 0u) return false;
    const size_t tok_cnt = shex_sz / 4u;
    std::vector<uint32_t> orig(tok_cnt);
    std::memcpy(orig.data(), shex_p, shex_sz);

    const uint32_t ver = orig[0];
    const uint32_t stype = (ver >> 16u) & 0xFFFFu;
    const uint32_t major = (ver >> 4u) & 0xFu;
    if (stype != 0u || major < 5u || orig[1] != tok_cnt) return false;

    size_t body_pos = 2u;
    size_t dcl_temps_pos = 0u;
    uint32_t orig_temps = 0u;
    bool has_cb0 = false, has_cb6 = false, has_t12 = false, has_siv_v0 = false, has_temps = false;

    while (body_pos < tok_cnt) {
        const uint32_t tok = orig[body_pos];
        const uint32_t op  = tok & 0x7FFu;
        const uint32_t tl  = ShexInstrLen(orig.data(), tok_cnt, body_pos);
        if (tl == 0u || body_pos + tl > tok_cnt) return false;
        if (!IsShexDeclOpcode(op)) break;

        if (op == 0x6Au) { // dcl_globalFlags: clear forceEarlyDepthStencil (bit 2 -> 1<<13) so discard is valid
            orig[body_pos] &= ~(0x4u << 11u);
        } else if (op == 0x59u && tl == 4u) { // dcl_constantbuffer
            const uint32_t slot = orig[body_pos + 2u];
            if (slot == 13u) return false;
            if (slot == 0u) { has_cb0 = true; if (orig[body_pos + 3u] < 57u) orig[body_pos + 3u] = 57u; }
            if (slot == 6u) { has_cb6 = true; if (orig[body_pos + 3u] < 1u)  orig[body_pos + 3u] = 1u; }
        } else if (op == 0xA2u && tl == 4u) { // dcl_resource_structured
            if (orig[body_pos + 2u] == 12u) has_t12 = true;
        } else if (op == 0x64u && tl == 4u) { // dcl_input_ps_siv
            if (orig[body_pos + 2u] == 0u && orig[body_pos + 3u] == 1u) {
                orig[body_pos + 1u] |= 0x70u; // ensure v0.xyz mask
                has_siv_v0 = true;
            }
        } else if (op == 0x68u && tl == 2u) { // dcl_temps
            orig_temps = orig[body_pos + 1u];
            if (orig_temps + kOccScratchTemps > 4096u) return false;
            dcl_temps_pos = body_pos;
            has_temps = true;
        }
        body_pos += tl;
    }
    if (body_pos >= tok_cnt) return false;

    // 4. Build patched SHEX token stream (insert missing decls before dcl_temps, inject snippet at body start)
    std::vector<uint32_t> patched;
    patched.reserve(tok_cnt + sizeof(kOccSnippetTokens) / 4u + 32u);

    const size_t insert_decl_at = has_temps ? dcl_temps_pos : body_pos;
    patched.insert(patched.end(), orig.begin(), orig.begin() + static_cast<ptrdiff_t>(insert_decl_at));

    auto push4 = [&](uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        patched.push_back(a); patched.push_back(b); patched.push_back(c); patched.push_back(d);
    };
    if (!has_cb0)    push4(0x04000059u, 0x00208E46u, 0x00000000u, 0x00000039u);
    if (!has_cb6)    push4(0x04000059u, 0x00208E46u, 0x00000006u, 0x00000001u);
    /* cb13[3] */    push4(0x04000059u, 0x00208E46u, 0x0000000Du, 0x00000003u);
    if (!has_t12)    push4(0x040000A2u, 0x00107000u, 0x0000000Cu, 0x00000330u);
    if (!has_siv_v0) push4(0x04002064u, 0x00101072u, 0x00000000u, 0x00000001u);

    if (has_temps) {
        patched.insert(patched.end(), orig.begin() + static_cast<ptrdiff_t>(insert_decl_at),
                       orig.begin() + static_cast<ptrdiff_t>(body_pos));
        const size_t new_temps_idx = patched.size() - (body_pos - dcl_temps_pos) + 1u;
        patched[new_temps_idx] = orig_temps + kOccScratchTemps;
    } else {
        patched.push_back(0x02000068u);
        patched.push_back(kOccScratchTemps);
    }

    const size_t snip_start = patched.size();
    patched.insert(patched.end(), std::begin(kOccSnippetTokens), std::end(kOccSnippetTokens));
    for (uint16_t off : kOccTempOffsets) {
        patched[snip_start + off] += orig_temps;
    }

    patched.insert(patched.end(), orig.begin() + static_cast<ptrdiff_t>(body_pos), orig.end());
    patched[1] = static_cast<uint32_t>(patched.size());

    // 5. Reassemble DXBC container with updated ISGN (v0 ReadWriteMask |= xyz) and patched SHEX
    const uint32_t new_shex_sz = static_cast<uint32_t>(patched.size() * 4u);
    uint32_t new_total = 32u + chunk_cnt * 4u;
    for (uint32_t i = 0; i < chunk_cnt; ++i) {
        new_total += 8u + (static_cast<int>(i) == idx_shex ? new_shex_sz : chunks[i].sz);
    }

    out_dxbc.resize(new_total);
    uint8_t* dst = out_dxbc.data();
    std::memcpy(dst, "DXBC", 4);
    std::memset(dst + 4u, 0, 16);
    WriteU32(dst + 20u, ReadU32(src + 20u));
    WriteU32(dst + 24u, new_total);
    WriteU32(dst + 28u, chunk_cnt);

    uint32_t cur_off = 32u + chunk_cnt * 4u;
    for (uint32_t i = 0; i < chunk_cnt; ++i) {
        WriteU32(dst + 32u + i * 4u, cur_off);
        WriteU32(dst + cur_off, chunks[i].tag);
        if (static_cast<int>(i) == idx_shex) {
            WriteU32(dst + cur_off + 4u, new_shex_sz);
            std::memcpy(dst + cur_off + 8u, patched.data(), new_shex_sz);
            cur_off += 8u + new_shex_sz;
        } else {
            WriteU32(dst + cur_off + 4u, chunks[i].sz);
            std::memcpy(dst + cur_off + 8u, src + chunks[i].off + 8u, chunks[i].sz);
            if (static_cast<int>(i) == idx_isgn) {
                // Mark SV_Position xyz as read by PS (ReadWriteMask at element byte +21)
                dst[cur_off + 8u + 8u + static_cast<size_t>(isgn_pos_elem) * 24u + 21u] |= 0x07u;
            }
            cur_off += 8u + chunks[i].sz;
        }
    }

    uint8_t digest[16]{};
    ComputeDxbcChecksum(out_dxbc.data(), out_dxbc.size(), digest);
    std::memcpy(out_dxbc.data() + 4u, digest, 16);
    return true;
}

} // namespace dxbc_occlusion
