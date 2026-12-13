// 精简 SHA-256（公开算法实现，无外部依赖）
#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>

namespace zl_sha {

inline uint32_t Rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

class Sha256 {
public:
    Sha256() { Reset(); }

    void Reset()
    {
        h_[0] = 0x6a09e667u; h_[1] = 0xbb67ae85u; h_[2] = 0x3c6ef372u; h_[3] = 0xa54ff53au;
        h_[4] = 0x510e527fu; h_[5] = 0x9b05688cu; h_[6] = 0x1f83d9abu; h_[7] = 0x5be0cd19u;
        len_ = 0;
        bufLen_ = 0;
    }

    void Update(const void* data, size_t n)
    {
        const uint8_t* p = (const uint8_t*)data;
        len_ += (uint64_t)n;
        while (n > 0) {
            size_t take = 64 - bufLen_;
            if (take > n) take = n;
            memcpy(buf_ + bufLen_, p, take);
            bufLen_ += take;
            p += take;
            n -= take;
            if (bufLen_ == 64) { Block(buf_); bufLen_ = 0; }
        }
    }

    void Final(uint8_t out[32])
    {
        uint64_t bits = len_ * 8;
        uint8_t pad = 0x80;
        Update(&pad, 1);
        uint8_t zero = 0;
        while (bufLen_ != 56) Update(&zero, 1);
        uint8_t lb[8];
        for (int i = 0; i < 8; ++i) lb[i] = (uint8_t)(bits >> (56 - i * 8));
        Update(lb, 8);
        for (int i = 0; i < 8; ++i) {
            out[i * 4 + 0] = (uint8_t)(h_[i] >> 24);
            out[i * 4 + 1] = (uint8_t)(h_[i] >> 16);
            out[i * 4 + 2] = (uint8_t)(h_[i] >> 8);
            out[i * 4 + 3] = (uint8_t)(h_[i]);
        }
    }

private:
    void Block(const uint8_t* p)
    {
        static const uint32_t K[64] = {
            0x428a2f98u,0x71374491u,0xb5c0fbcfu,0xe9b5dba5u,0x3956c25bu,0x59f111f1u,0x923f82a4u,0xab1c5ed5u,
            0xd807aa98u,0x12835b01u,0x243185beu,0x550c7dc3u,0x72be5d74u,0x80deb1feu,0x9bdc06a7u,0xc19bf174u,
            0xe49b69c1u,0xefbe4786u,0x0fc19dc6u,0x240ca1ccu,0x2de92c6fu,0x4a7484aau,0x5cb0a9dcu,0x76f988dau,
            0x983e5152u,0xa831c66du,0xb00327c8u,0xbf597fc7u,0xc6e00bf3u,0xd5a79147u,0x06ca6351u,0x14292967u,
            0x27b70a85u,0x2e1b2138u,0x4d2c6dfcu,0x53380d13u,0x650a7354u,0x766a0abbu,0x81c2c92eu,0x92722c85u,
            0xa2bfe8a1u,0xa81a664bu,0xc24b8b70u,0xc76c51a3u,0xd192e819u,0xd6990624u,0xf40e3585u,0x106aa070u,
            0x19a4c116u,0x1e376c08u,0x2748774cu,0x34b0bcb5u,0x391c0cb3u,0x4ed8aa4au,0x5b9cca4fu,0x682e6ff3u,
            0x748f82eeu,0x78a5636fu,0x84c87814u,0x8cc70208u,0x90befffau,0xa4506cebu,0xbef9a3f7u,0xc67178f2u };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i)
            w[i] = ((uint32_t)p[i * 4] << 24) | ((uint32_t)p[i * 4 + 1] << 16) |
                   ((uint32_t)p[i * 4 + 2] << 8) | (uint32_t)p[i * 4 + 3];
        for (int i = 16; i < 64; ++i) {
            uint32_t s0 = Rotr(w[i - 15], 7) ^ Rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            uint32_t s1 = Rotr(w[i - 2], 17) ^ Rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3];
        uint32_t e = h_[4], f = h_[5], g = h_[6], hh = h_[7];
        for (int i = 0; i < 64; ++i) {
            uint32_t S1 = Rotr(e, 6) ^ Rotr(e, 11) ^ Rotr(e, 25);
            uint32_t ch = (e & f) ^ ((~e) & g);
            uint32_t t1 = hh + S1 + ch + K[i] + w[i];
            uint32_t S0 = Rotr(a, 2) ^ Rotr(a, 13) ^ Rotr(a, 22);
            uint32_t mj = (a & b) ^ (a & c) ^ (b & c);
            uint32_t t2 = S0 + mj;
            hh = g; g = f; f = e; e = d + t1;
            d = c; c = b; b = a; a = t1 + t2;
        }
        h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d;
        h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += hh;
    }

    uint32_t h_[8];
    uint64_t len_;
    uint8_t  buf_[64];
    size_t   bufLen_;
};

// 计算文件 SHA-256，输出 64 位小写十六进制
inline bool FileHex(const wchar_t* path, wchar_t* out65)
{
    if (!out65) return false;
    out65[0] = 0;
    FILE* f = _wfopen(path, L"rb");
    if (!f) return false;
    Sha256 s;
    unsigned char buf[65536];
    for (;;) {
        size_t n = fread(buf, 1, sizeof(buf), f);
        if (n == 0) break;
        s.Update(buf, n);
    }
    bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) return false;
    uint8_t d[32];
    s.Final(d);
    const wchar_t* hex = L"0123456789abcdef";
    for (int i = 0; i < 32; ++i) {
        out65[i * 2 + 0] = hex[d[i] >> 4];
        out65[i * 2 + 1] = hex[d[i] & 0xF];
    }
    out65[64] = 0;
    return true;
}

} // namespace zl_sha
