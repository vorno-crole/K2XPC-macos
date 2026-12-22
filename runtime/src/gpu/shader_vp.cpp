// Vertex microcode to SPIR-V, including vertex fetch: attributes are read from raw big-endian guest data in storage buffers, so the
// CPU never converts vertices and pipelines carry no vertex input state.
#include "shader.h"
#include "spirv.h"
#include <algorithm>
#include <cstdio>
#include <set>
using spvb::Id; using spvb::Words;

namespace rsx {
namespace {
enum VOp : u32 { vNOP, vMOV, vMUL, vADD, vMAD, vDP3, vDPH, vDP4, vDST, vMIN, vMAX, vSLT, vSGE, vARL, vFRC, vFLR, vSEQ, vSFL, vSGT, vSLE, vSNE, vSTR, vSSG, vARR, vARA, vTXL };
enum SOp : u32 { sNOP, sMOV, sRCP, sRCC, sRSQ, sEXP, sLOG, sLIT, sBRA, sBRI, sCAL, sCLI, sRET, sLG2, sEX2, sSIN, sCOS, sBRB, sCLB, sPSH, sPOP };
u32 bits(u32 v, u32 lo, u32 n) { return v >> lo & ((1u << n) - 1); }
u32 be32(const u8* p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }
// operands used by each vector operation, as a bit mask
u32 vec_sources(u32 op) { switch (op) { case vNOP: case vSFL: case vSTR: return 0; case vMOV: case vARL: case vARR: case vFRC: case vFLR: case vSSG: return 1; case vADD: return 5; case vMAD: return 7; default: return 3; } }

struct Src { u32 type, tmp, swz[4]; bool neg, abs; };
struct Inst {
    u32 a, b, c, d; Src s[3];
    explicit Inst(const u8* p) : a(be32(p)), b(be32(p + 4)), c(be32(p + 8)), d(be32(p + 12)) {
        u32 raw[3] = { bits(b, 0, 8) << 9 | bits(c, 23, 9), bits(c, 6, 17), bits(c, 0, 6) << 11 | bits(d, 21, 11) };
        for (int k = 0; k < 3; k++) { u32 v = raw[k]; s[k] = { bits(v, 0, 2), bits(v, 2, 6), { bits(v, 14, 2), bits(v, 12, 2), bits(v, 10, 2), bits(v, 8, 2) }, bits(v, 16, 1) != 0, bits(a, 21 + k, 1) != 0 }; }
    }
    u32 addr_swz() const { return bits(a, 0, 2); }
    u32 cc_swz(int k) const { return bits(a, 8 - 2 * k, 2); }
    u32 cc() const { return bits(a, 10, 3); }
    bool cc_test() const { return bits(a, 13, 1); }
    bool cc_set() const { return bits(a, 14, 1) | bits(a, 29, 1); }
    u32 vtmp() const { return bits(a, 15, 6); }
    u32 addr_reg() const { return bits(a, 24, 1); }
    u32 cc_reg() const { return bits(a, 25, 1); }
    bool sat() const { return bits(a, 26, 1); }
    bool index_input() const { return bits(a, 27, 1); }
    bool vec_out() const { return bits(a, 30, 1); }
    bool unknown() const { return bits(a, 28, 1) || bits(a, 31, 1); }
    u32 input() const { return bits(b, 8, 4); }
    u32 konst() const { return bits(b, 12, 10); }
    u32 vec() const { return bits(b, 22, 5); }
    u32 sca() const { return bits(b, 27, 5); }
    bool end() const { return d & 1; }
    bool index_const() const { return bits(d, 1, 1); }
    u32 dst() const { return bits(d, 2, 5); }
    u32 stmp() const { return bits(d, 7, 6); }
    bool vmask(int k) const { return bits(d, 16 - k, 1); }
    bool smask(int k) const { return bits(d, 20 - k, 1); }
    bool uses(int k) const { return vec_sources(vec()) >> k & 1 || (k == 2 && sca() != sNOP); }
};
[[noreturn]] void fail(const char* what, u32 v, u32 at) { char b[128]; snprintf(b, sizeof b, "vertex program: %s %X at instruction %u", what, v, at); throw Unhandled(b); }

struct Vp : spvb::Builder {
    const u8* code; const VpInfo& info; const VpOptions& opt;
    Id zero, one, half = 0, ubo = 0, data = 0, vindex = 0, attr_member = 0, const_member = 0;
    Id tmp[64][4]{}, out[16][4]{}, cc[2][4]{}, addr[2][4]{}, in[16][4]{};
    std::set<Id> wild;                                                   // values that may be infinite or NaN

    Vp(const u8* c, const VpInfo& i, const VpOptions& o) : code(c), info(i), opt(o) {
        zero = f(0); one = f(1);
        for (auto& r : tmp) for (Id& x : r) x = zero;
        for (auto& r : out) for (int k = 0; k < 4; k++) r[k] = k == 3 ? one : zero;
        for (auto& r : cc) for (Id& x : r) x = zero;
        for (auto& r : addr) for (Id& x : r) x = i_(0);
    }
    Id i_(int32_t v) { return i(v); }
    // Vertex arithmetic must give identical positions in every pass that draws the same mesh, so nothing may be fused or reordered.
    // KZ_VP_EXACT=0 (tests): no NoContraction. On Metal each marked operation becomes a call to an unoptimised helper (SPIRV-Cross's spvFAdd and spvFMul are
    // [[clang::optnone]]); the position is Invariant, which MoltenVK compiles with preserveInvariance, Metal's own guarantee of reproducible positions.
    static inline const bool exact = [] { const char* e = getenv("KZ_VP_EXACT"); return !e || *e != '0'; }();
    Id fop(spv::Op o, Id a, Id b) { Id r = op(o, t_f32, { a, b }); if (exact) dec(r, spv::DecorationNoContraction); if (wild.count(a) || wild.count(b)) wild.insert(r); return r; }
    Id add(Id a, Id b) { return fop(spv::OpFAdd, a, b); }
    // 0 * anything = 0, including infinity and NaN. Only products that can meet such a value pay for the test.
    Id mul(Id a, Id b) {
        Id r = fop(spv::OpFMul, a, b); if (!wild.count(r)) return r;
        if (wild.count(b)) r = op(spv::OpSelect, t_f32, { op(spv::OpFOrdEqual, t_bool, { a, zero }), zero, r });
        if (wild.count(a)) r = op(spv::OpSelect, t_f32, { op(spv::OpFOrdEqual, t_bool, { b, zero }), zero, r });
        wild.insert(r); return r;
    }
    Id mark(Id v) { wild.insert(v); return v; }
    Id ext1(GLSLstd450 e, Id a) { Id r = ext(e, t_f32, { a }); if (wild.count(a)) wild.insert(r); return r; }
    Id ext2(GLSLstd450 e, Id a, Id b) { Id r = ext(e, t_f32, { a, b }); if (wild.count(a) || wild.count(b)) wild.insert(r); return r; }
    Id clampf(Id v, float lo, float hi) { return ext(GLSLstd450NClamp, t_f32, { v, f(lo), f(hi) }); }
    Id recip(Id v) { return mark(op(spv::OpFDiv, t_f32, { one, v })); }
    Id uop(spv::Op o, Id a, Id b) { return op(o, t_u32, { a, b }); }

    // ---- vertex fetch
    Id word(Id index) { return load(t_u32, chain(spv::StorageClassStorageBuffer, t_u32, data, { i_(0), index })); }
    Id word_at(Id byte, bool aligned) {
        Id w = uop(spv::OpShiftRightLogical, byte, u(2)), a = word(w); if (aligned) return a;
        Id s = uop(spv::OpBitwiseAnd, uop(spv::OpShiftLeftLogical, byte, u(3)), u(31)), b = word(uop(spv::OpIAdd, w, u(1)));
        Id hi = uop(spv::OpShiftLeftLogical, uop(spv::OpShiftLeftLogical, b, uop(spv::OpISub, u(31), s)), u(1)); // (b << 32 - s), also right for s = 0
        return uop(spv::OpBitwiseOr, uop(spv::OpShiftRightLogical, a, s), hi);
    }
    Id swap(Id w) {
        Id a = uop(spv::OpShiftLeftLogical, w, u(24)), b = uop(spv::OpShiftLeftLogical, uop(spv::OpBitwiseAnd, w, u(0xFF00)), u(8));
        Id c = uop(spv::OpBitwiseAnd, uop(spv::OpShiftRightLogical, w, u(8)), u(0xFF00)), d = uop(spv::OpShiftRightLogical, w, u(24));
        return uop(spv::OpBitwiseOr, uop(spv::OpBitwiseOr, a, b), uop(spv::OpBitwiseOr, c, d));
    }
    Id sfield(Id w, u32 lo, u32 n) { return op(spv::OpConvertSToF, t_f32, { op(spv::OpBitFieldSExtract, t_i32, { op(spv::OpBitcast, t_i32, { w }), u(lo), u(n) }) }); }
    Id ufield(Id w, u32 lo, u32 n) { return op(spv::OpConvertUToF, t_f32, { op(spv::OpBitFieldUExtract, t_u32, { w, u(lo), u(n) }) }); }
    Id snorm(Id w, u32 lo, u32 n) { return ext(GLSLstd450FMax, t_f32, { op(spv::OpFDiv, t_f32, { sfield(w, lo, n), f((float)((1 << (n - 1)) - 1)) }), f(-1) }); }
    void fetch(u32 n, u32 slot) {
        const VertexAttrib& a = opt.attr[n]; Id desc = load(v_u[4], chain(spv::StorageClassUniform, v_u[4], ubo, { u(attr_member), u(slot) }));
        Id idx = op(spv::OpBitcast, t_u32, { load(t_i32, vindex) });
        if (a.freq) idx = uop(a.freq == 1 ? spv::OpUDiv : spv::OpUMod, idx, extract(t_u32, desc, 2));
        Id at = uop(spv::OpIAdd, extract(t_u32, desc, 0), uop(spv::OpIMul, idx, extract(t_u32, desc, 1)));
        bool al = a.flags & 1; Id* r = in[n];
        r[0] = r[1] = r[2] = zero; r[3] = one;
        auto w = [&](u32 k) { return word_at(k ? uop(spv::OpIAdd, at, u(k * 4)) : at, al); };
        if (a.type != VT_CMP && (a.size < 1 || a.size > 4)) fail("attribute size", a.size, n);
        switch (a.type) {
        case VT_NATIVE: for (u32 k = 0; k < 4; k++) r[k] = op(spv::OpBitcast, t_f32, { w(k) }); break;
        case VT_F: for (u32 k = 0; k < a.size; k++) r[k] = op(spv::OpBitcast, t_f32, { swap(w(k)) }); break;
        case VT_S1: case VT_S32K: case VT_SF: for (u32 k = 0; k < a.size; k += 2) {
            Id q = swap(w(k / 2)), h = a.type == VT_SF ? ext(GLSLstd450UnpackHalf2x16, v_f[2], { q }) : 0;
            for (u32 j = 0; j < 2 && k + j < a.size; j++) r[k + j] = h ? extract(t_f32, h, 1 - j) : a.type == VT_S1 ? snorm(q, 16 - 16 * j, 16) : sfield(q, 16 - 16 * j, 16);
        } break;
        case VT_UB: case VT_UB256: { Id q = w(0); // bytes in memory order
            for (u32 k = 0; k < a.size; k++) { r[k] = ufield(q, k * 8, 8); if (a.type == VT_UB) r[k] = op(spv::OpFDiv, t_f32, { r[k], f(255) }); } break; }
        case VT_CMP: { Id q = swap(w(0)); r[0] = snorm(q, 0, 11); r[1] = snorm(q, 11, 11); r[2] = snorm(q, 22, 10); break; }
        default: fail("attribute type", a.type, n);
        }
    }

    Words run();
    void write(const Inst& i, Id (&dst)[4], bool (Inst::*mask)(int) const, const Id v[4]);
};

void Vp::write(const Inst& i, Id (&dst)[4], bool (Inst::*mask)(int) const, const Id v[4]) {
    static const spv::Op ops[] = { spv::OpNop, spv::OpFOrdLessThan, spv::OpFOrdEqual, spv::OpFOrdLessThanEqual, spv::OpFOrdGreaterThan, spv::OpFUnordNotEqual, spv::OpFOrdGreaterThanEqual };
    Id nv[4]; memcpy(nv, dst, sizeof nv); bool always = i.cc() == 7 || !i.cc_test();
    if (!always && !i.cc()) return;
    for (int k = 0; k < 4; k++) if ((i.*mask)(k)) {
        if (always) { nv[k] = v[k]; continue; }
        nv[k] = op(spv::OpSelect, t_f32, { op(ops[i.cc()], t_bool, { cc[i.cc_reg()][i.cc_swz(k)], zero }), v[k], dst[k] });
        if (wild.count(v[k]) || wild.count(dst[k])) wild.insert(nv[k]);
    }
    memcpy(dst, nv, sizeof nv);
}

Words Vp::run() {
    Words members{ v_f[4], v_f[4] }, offs{ 0, 16 }; u32 na = (u32)__builtin_popcount(info.in_mask), nc = info.indexed ? 512 : (u32)info.consts.size();
    if (na) { attr_member = (u32)members.size(); members.push_back(array(v_u[4], na, 16)); offs.push_back(32); }
    if (nc) { const_member = (u32)members.size(); members.push_back(array(v_f[4], nc, 16)); offs.push_back(32 + 16 * na); }
    ubo = block(spv::StorageClassUniform, members, offs, SET_STATE, B_VS);
    if (na) data = block(spv::StorageClassStorageBuffer, { rt_array(t_u32, 4) }, { 0 }, SET_STATE, B_VERTEX, true);
    if (na || opt.capture) { vindex = global_var(spv::StorageClassInput, t_i32); dec(vindex, spv::DecorationBuiltIn, { spv::BuiltInVertexIndex }); }
    for (u32 n = 0, slot = 0; n < 16; n++) if (info.in_mask >> n & 1) fetch(n, slot++);

    for (u32 at = 0; at < info.count; at++) {
        Inst i(code + at * 16); if (i.unknown()) fail("unknown bits, word", i.a, at);
        Id cache[3][4]{};
        auto src = [&](int k, int c) -> Id {
            if (cache[k][c]) return cache[k][c];
            const Src& s = i.s[k]; u32 z = s.swz[c]; Id v;
            if (s.type == 1) v = tmp[s.tmp][z];
            else if (s.type == 2) { if (i.index_input()) fail("indexed input, word", i.a, at); v = in[i.input()][z]; }
            else if (s.type == 3) {
                Id slot;
                if (i.index_const()) slot = op(spv::OpBitwiseAnd, t_i32, { op(spv::OpIAdd, t_i32, { addr[i.addr_reg()][i.addr_swz()], i_((int)i.konst()) }), i_(511) });
                else slot = i_(info.indexed ? (int)(i.konst() & 511) : (int)(std::lower_bound(info.consts.begin(), info.consts.end(), (u16)i.konst()) - info.consts.begin()));
                v = load(t_f32, chain(spv::StorageClassUniform, t_f32, ubo, { u(const_member), slot, u(z) }));
            } else fail("source type", s.type, at);
            bool w = wild.count(v);
            if (s.abs) v = ext(GLSLstd450FAbs, t_f32, { v });
            if (s.neg) v = op(spv::OpFNegate, t_f32, { v });
            if (w) wild.insert(v);
            return cache[k][c] = v;
        };
        auto dot = [&](int n) { Id a = mul(src(0, 0), src(1, 0)); for (int c = 1; c < n; c++) a = add(a, mul(src(0, c), src(1, c))); return a; };
        Id v[4]{}, s[4]{}; u32 o = i.vec(), sc = i.sca();
        auto each = [&](auto fn) { for (int c = 0; c < 4; c++) if (i.vmask(c)) v[c] = fn(c); };
        auto cmp = [&](spv::Op q) { each([&](int c) { Id a = src(0, c), b = src(1, c); return op(spv::OpSelect, t_f32, { op(q, t_bool, { a, b }), one, zero }); }); };
        Id all = 0, address[4]{};
        switch (o) {
        case vNOP: break;
        case vMOV: each([&](int c) { return src(0, c); }); break;
        case vMUL: each([&](int c) { Id a = src(0, c); return mul(a, src(1, c)); }); break;
        case vADD: each([&](int c) { Id a = src(0, c); return add(a, src(2, c)); }); break;
        case vMAD: each([&](int c) { Id a = src(0, c), b = src(1, c); return add(mul(a, b), src(2, c)); }); break;
        case vDP3: all = dot(3); break;
        case vDP4: all = dot(4); break;
        case vDPH: all = add(dot(3), src(1, 3)); break;
        case vDST: each([&](int c) { return c == 0 ? one : c == 1 ? mul(src(0, 1), src(1, 1)) : c == 2 ? src(0, 2) : src(1, 3); }); break;
        case vMIN: each([&](int c) { Id a = src(0, c); return ext2(GLSLstd450NMin, a, src(1, c)); }); break;
        case vMAX: each([&](int c) { Id a = src(0, c); return ext2(GLSLstd450NMax, a, src(1, c)); }); break;
        case vSLT: cmp(spv::OpFOrdLessThan); break;
        case vSGE: cmp(spv::OpFOrdGreaterThanEqual); break;
        case vSEQ: cmp(spv::OpFOrdEqual); break;
        case vSGT: cmp(spv::OpFOrdGreaterThan); break;
        case vSLE: cmp(spv::OpFOrdLessThanEqual); break;
        case vSNE: cmp(spv::OpFUnordNotEqual); break;
        case vSFL: all = zero; break;
        case vSTR: all = one; break;
        case vFRC: each([&](int c) { return ext1(GLSLstd450Fract, src(0, c)); }); break;
        case vFLR: each([&](int c) { return ext1(GLSLstd450Floor, src(0, c)); }); break;
        case vSSG: each([&](int c) { return ext(GLSLstd450FSign, t_f32, { src(0, c) }); }); break;
        case vARL: case vARR:
            if (i.cc_test() && i.cc() != 7) fail("conditional address load, word", i.a, at);
            if (i.vtmp() > 1) fail("address register", i.vtmp(), at);
            for (int c = 0; c < 4; c++) if (i.vmask(c)) address[c] = op(spv::OpConvertFToS, t_i32, { ext(o == vARL ? GLSLstd450Floor : GLSLstd450RoundEven, t_f32, { clampf(src(0, c), -512, 511) }) });
            break;
        default: fail("vector opcode", o, at);
        }
        if (all) for (Id& x : v) x = all;
        Id sall = 0;
        if (sc != sNOP) {
            Id x = sc == sMOV || sc == sLIT ? 0 : src(2, 0);
            auto mag = [&] { return ext1(GLSLstd450FAbs, x); };
            switch (sc) {
            case sMOV: for (int c = 0; c < 4; c++) if (i.smask(c)) s[c] = src(2, c); break;
            case sRCP: sall = recip(x); break;
            case sRCC: { Id r = recip(x); sall = op(spv::OpSelect, t_f32, { op(spv::OpFOrdLessThan, t_bool, { r, zero }), clampf(r, -1.884467e+19f, -5.42101e-20f), clampf(r, 5.42101e-20f, 1.884467e+19f) }); break; }
            case sRSQ: sall = mark(ext(GLSLstd450InverseSqrt, t_f32, { mag() })); break;
            case sEX2: sall = mark(ext(GLSLstd450Exp2, t_f32, { x })); break;
            case sLG2: sall = mark(ext(GLSLstd450Log2, t_f32, { mag() })); break;
            case sSIN: sall = ext1(GLSLstd450Sin, x); break;
            case sCOS: sall = ext1(GLSLstd450Cos, x); break;
            case sEXP: { Id fl = ext1(GLSLstd450Floor, x); s[0] = mark(ext(GLSLstd450Exp2, t_f32, { fl })); s[1] = ext1(GLSLstd450Fract, x); s[2] = mark(ext(GLSLstd450Exp2, t_f32, { x })); s[3] = one; break; }
            case sLOG: { Id a = mag(), l = mark(ext(GLSLstd450Log2, t_f32, { a })), e = ext1(GLSLstd450Floor, l); s[0] = e; s[1] = mark(op(spv::OpFDiv, t_f32, { a, ext(GLSLstd450Exp2, t_f32, { e }) })); s[2] = l; s[3] = one; break; }
            case sLIT: {
                Id dif = src(2, 0), spec = src(2, 1), p = clampf(src(2, 3), -127.9961f, 127.9961f); s[0] = s[3] = one; s[1] = ext(GLSLstd450NMax, t_f32, { dif, zero });
                s[2] = mark(op(spv::OpSelect, t_f32, { op(spv::OpFOrdGreaterThan, t_bool, { dif, zero }), ext(GLSLstd450Pow, t_f32, { ext(GLSLstd450NMax, t_f32, { spec, zero }), p }), zero })); break; }
            default: fail("scalar opcode", sc, at);
            }
            if (sall) for (Id& y : s) y = sall;
        }
        if (i.sat()) { for (int c = 0; c < 4; c++) { if (v[c]) v[c] = clampf(v[c], 0, 1); if (s[c]) s[c] = clampf(s[c], 0, 1); } }
        // Both halves have read their operands; now they write. Condition tests use the old flags.
        u32 dst = i.dst(); if (dst != 31 && dst > 15) fail("output", dst, at);
        bool vec_live = o != vNOP && o != vARL && o != vARR;
        Id old_cc[4]; memcpy(old_cc, cc[i.cc_reg()], sizeof old_cc); Id new_cc[4]; memcpy(new_cc, old_cc, sizeof new_cc);
        if (vec_live) {
            if (i.vec_out() && dst != 31) write(i, out[dst], &Inst::vmask, v);
            if (i.vtmp() != 63) write(i, tmp[i.vtmp()], &Inst::vmask, v);
            if (i.cc_set()) write(i, new_cc, &Inst::vmask, v);
        }
        if (sc != sNOP) {
            if (!i.vec_out() && dst != 31) write(i, out[dst], &Inst::smask, s);
            if (i.stmp() != 63) write(i, tmp[i.stmp()], &Inst::smask, s);
            if (i.cc_set() && !vec_live) write(i, new_cc, &Inst::smask, s); // with both units active the vector result drives the flags
        }
        if (o == vARL || o == vARR) for (int c = 0; c < 4; c++) if (address[c]) addr[i.vtmp()][c] = address[c];
        memcpy(cc[i.cc_reg()], new_cc, sizeof new_cc);
    }

    auto vec4 = [&](const Id* c) { return op(spv::OpCompositeConstruct, v_f[4], { c[0], c[1], c[2], c[3] }); };
    Id per = raw_type(spv::OpTypeStruct, { v_f[4], t_f32 }); dec(per, spv::DecorationBlock);
    mdec(per, 0, spv::DecorationBuiltIn, { spv::BuiltInPosition }); mdec(per, 1, spv::DecorationBuiltIn, { spv::BuiltInPointSize }); mdec(per, 0, spv::DecorationInvariant);
    Id gl = global_var(spv::StorageClassOutput, per);
    if (opt.capture) {
        cap(spv::CapabilityShader); Id buf = block(spv::StorageClassStorageBuffer, { rt_array(v_f[4], 16) }, { 0 }, SET_CAPTURE, 0);
        Id base = op(spv::OpIMul, t_i32, { load(t_i32, vindex), i_(16) });
        for (u32 n = 0; n < 16; n++) if (info.out_mask >> n & 1) store(chain(spv::StorageClassStorageBuffer, v_f[4], buf, { i_(0), op(spv::OpIAdd, t_i32, { base, i_(n) }) }), vec4(out[n]));
        store(chain(spv::StorageClassOutput, v_f[4], gl, { i_(0) }), composite_const(v_f[4], { zero, zero, zero, one })); store(chain(spv::StorageClassOutput, t_f32, gl, { i_(1) }), one);
        return finish(spv::ExecutionModelVertex);
    }
    // fragment input numbers: COL0 1, COL1 2, FOGC 3, TEXn 4 + n, TEX9 13 (shares output 6 with the point size), back colours 14 and 15
    static const u8 loc[16] = { 0, 1, 2, 14, 15, 3, 13, 4, 5, 6, 7, 8, 9, 10, 11, 12 };
    for (u32 n = 1; n < 16; n++) if (loc[n] < 14 && opt.reads >> loc[n] & 1) { // only what the fragment program reads
        Id var = global_var(spv::StorageClassOutput, v_f[4]); dec(var, spv::DecorationLocation, { loc[n] }); store(var, vec4(out[n]));
    }
    auto uni = [&](u32 m, u32 c) { return load(t_f32, chain(spv::StorageClassUniform, t_f32, ubo, { u(m), u(c) })); };
    Id p[4]; for (u32 c = 0; c < 3; c++) p[c] = add(fop(spv::OpFMul, out[0][c], uni(0, c)), fop(spv::OpFMul, out[0][3], uni(1, c)));
    p[3] = out[0][3]; store(chain(spv::StorageClassOutput, v_f[4], gl, { i_(0) }), vec4(p));
    if (opt.points) store(chain(spv::StorageClassOutput, t_f32, gl, { i_(1) }), fop(spv::OpFMul, info.out_mask >> 6 & 1 ? out[6][0] : uni(0, 3), uni(1, 3)));
    return finish(spv::ExecutionModelVertex);
}
} // namespace

VpInfo vp_scan(const u8* code, u32 max_instructions) {
    VpInfo r; std::set<u16> used;
    for (u32 at = 0;; at++) {
        if (at >= max_instructions) throw Unhandled("vertex program without an end");
        Inst i(code + at * 16);
        for (int k = 0; k < 3; k++) if (i.uses(k)) {
            if (i.s[k].type == 2) r.in_mask |= 1u << i.input();
            if (i.s[k].type == 3) { if (i.index_const()) r.indexed = true; used.insert((u16)i.konst()); if (i.konst() > 511) fail("constant", i.konst(), at); }
        }
        if (i.dst() < 16 && ((i.vec_out() && i.vec() != vNOP) || (!i.vec_out() && i.sca() != sNOP))) r.out_mask |= 1u << i.dst();
        r.count = at + 1; if (i.end()) break;
    }
    if (!r.indexed) r.consts.assign(used.begin(), used.end());
    return r;
}
std::vector<u32> vp_translate(const u8* code, const VpInfo& info, const VpOptions& opt) { return Vp(code, info, opt).run(); }
}
