// ЫвакОС - формат .ykm: языковая модель, подготовленная для ядра.

#pragma once
#include "../types.h"
#include "progress.hpp"

namespace yvak::ai {
constexpr u32 YKM_MAGIC = 0x314D4B59;
constexpr int YKM_NAME_CAP = 48;

enum TensorType : u32 {
    T_F32  = 0,
    T_Q8_0 = 1,
    T_Q4_0 = 2,
};

struct __attribute__((packed)) Header {
    u32 magic;
    u32 version;
    u32 headerSize;
    u32 quantMode;

    u32 nLayers;
    u32 nHeads;
    u32 nKvHeads;
    u32 dModel;
    u32 dHead;
    u32 dFfn;
    u32 nVocab;
    u32 ctxMax;

    float rmsEps;
    float ropeBase;
    u32 bos;
    u32 eos;

    u64 tokOffset;
    u64 tokSize;
    u32 nTensors;
};

struct __attribute__((packed)) Entry {
    char name[YKM_NAME_CAP];
    u32  type;
    u32  nDims;
    u64  dims[4];
    u64  offset;
    u64  size;
};

struct Tensor {
    const u8* data = nullptr;
    u32 type = T_F32;
    u32 rowLen = 0;
    u32 nRows = 0;
    explicit operator bool() const { return data != nullptr; }
};

class Model {
public:
    bool open(const u8* blob, u64 size);
    bool valid() const { return m_hdr != nullptr; }

    const Header& hdr() const { return *m_hdr; }
    const u8* tokBlob() const { return m_base + m_hdr->tokOffset; }
    u64 tokSize() const { return m_hdr->tokSize; }

    Tensor find(const char* name) const;

    Tensor findLayer(u32 layer, const char* suffix) const;

    const char* error() const { return m_error; }

private:
    const u8* m_base = nullptr;
    u64 m_size = 0;
    const Header* m_hdr = nullptr;
    const Entry* m_table = nullptr;
    const char* m_error = "";
};

void dequantRow(const Tensor& t, u32 row, float* out);

float dotRow(const Tensor& t, u32 row, const float* x);

void matvec(const Tensor& t, const float* x, float* y);
}
