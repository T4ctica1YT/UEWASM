// SSE instructions: explicit forms, then sse.h's XFN helpers for the rest.
use iced_x86::OpKind;

use crate::func::{h, is_imm, mask, Func, Unsup, R};

pub type Handler = fn(&mut Func, &str) -> R<()>;

fn un<T>(s: &str) -> R<T> {
    Err(Unsup(s.into()))
}

fn is_x(f: &Func, i: u32) -> bool {
    f.ins.op_kind(i) == OpKind::Register && f.reg(f.ins.op_register(i)).map_or(false, |r| r.0 == 'x')
}

fn store_x(f: &mut Func, val: &str, n: u32) -> R<()> {
    let a = f.addr()?;
    f.emit(format!("XST({a}, {val}, {n});"));
    Ok(())
}

const SHIFTS: [&str; 8] = ["PSLLW", "PSLLD", "PSLLQ", "PSRLW", "PSRLD", "PSRLQ", "PSRAW", "PSRAD"];

/// the MMX register an operand names (MM0-MM7), if it is one
fn mm_reg(f: &Func, i: u32) -> Option<u32> {
    if i >= f.ins.op_count() || f.ins.op_kind(i) != OpKind::Register {
        return None;
    }
    let n = f.ins.op_register(i) as u32;
    let b = iced_x86::Register::MM0 as u32;
    if n >= b && n <= b + 7 { Some(n - b) } else { None }
}
fn uses_mm(f: &Func) -> bool {
    (0..f.ins.op_count()).any(|i| mm_reg(f, i).is_some())
}

pub fn lookup(f: &Func, m: &str) -> Option<Handler> {
    if m == "FEMMS" || ((m != "EMMS") && uses_mm(f)) {
        return Some(mmx);
    }
    let e: Option<Handler> = match m {
        "MOVAPS" | "MOVUPS" | "MOVAPD" | "MOVUPD" | "MOVDQA" | "MOVDQU" | "LDDQU" | "MOVNTPS" | "MOVNTPD" | "MOVNTDQ" | "MOVNTDQA"
        | "VMOVAPS" | "VMOVUPS" | "VMOVAPD" | "VMOVUPD" | "VMOVDQA" | "VMOVDQU" | "VLDDQU" | "VMOVNTPS" | "VMOVNTDQ" => Some(mov128),
        "MOVSS" | "VMOVSS" => Some(movss),
        "MOVSD" | "VMOVSD" => Some(movsd),
        "MOVD" | "MOVQ" | "VMOVD" | "VMOVQ" => Some(movdq),
        "MOVLPS" | "MOVLPD" | "MOVHPS" | "MOVHPD" => Some(movlh),
        "MOVHLPS" => Some(movhlps),
        "MOVLHPS" => Some(movlhps),
        "MOVMSKPS" | "MOVMSKPD" | "PMOVMSKB" | "VMOVMSKPS" | "VMOVMSKPD" | "VPMOVMSKB" => Some(movmsk),
        "CVTSI2SS" | "CVTSI2SD" | "VCVTSI2SS" | "VCVTSI2SD" => Some(cvtsi2),
        "CVTTSS2SI" | "CVTTSD2SI" | "CVTSS2SI" | "CVTSD2SI" | "VCVTTSS2SI" | "VCVTTSD2SI" | "VCVTSS2SI" | "VCVTSD2SI" => Some(cvt2si),
        "UCOMISS" | "COMISS" | "VUCOMISS" | "VCOMISS" => Some(ucomiss),
        "UCOMISD" | "COMISD" | "VUCOMISD" | "VCOMISD" => Some(ucomisd),
        "PEXTRB" | "PEXTRW" | "PEXTRD" | "PEXTRQ" | "EXTRACTPS" | "VPEXTRB" | "VPEXTRW" | "VPEXTRD" | "VPEXTRQ" | "VEXTRACTPS" => Some(pextr),
        "PINSRB" | "PINSRW" | "PINSRD" | "PINSRQ" => Some(pinsr),
        "PTEST" | "VPTEST" => Some(ptest),
        "PCMPESTRI" | "PCMPISTRI" | "PCMPESTRM" | "PCMPISTRM" | "PCMPESTRI64" | "PCMPISTRI64" | "PCMPESTRM64" | "PCMPISTRM64"
        | "VPCMPESTRI64" | "VPCMPESTRM64" | "VPCMPESTRI" | "VPCMPISTRI" | "VPCMPESTRM" | "VPCMPISTRM" => Some(pcmpstr),
        "CRC32" => Some(crc32),
        "LDMXCSR" | "VLDMXCSR" => Some(ldmxcsr),
        "STMXCSR" | "VSTMXCSR" => Some(stmxcsr),
        "MOVNTI" => Some(movnti),
        "BLENDVPS" | "BLENDVPD" | "PBLENDVB" => Some(blendv),
        "VZEROUPPER" | "VZEROALL" | "EMMS" => Some(vzu),
        _ => None,
    };
    if e.is_some() {
        return e;
    }
    let base = m.strip_prefix('V').unwrap_or(m);
    if f.c.generic.contains(base) || f.c.generic.contains(m) {
        return Some(generic);
    }
    None
}

fn mov128(f: &mut Func, _m: &str) -> R<()> {
    if is_x(f, 0) {
        let d = f.xmm(0)?;
        let s = f.xsrc(1, Some(16))?;
        f.emit(format!("c->x[{d}] = {s};"));
    } else {
        let s = format!("c->x[{}]", f.xmm(1)?);
        store_x(f, &s, 16)?;
    }
    Ok(())
}

fn movs(f: &mut Func, n: u32) -> R<()> {
    if f.ins.op_count() == 3 {
        let (d, a, b) = (f.xmm(0)?, f.xmm(1)?, f.xmm(2)?);
        f.emit(format!("{{ XMM t_ = c->x[{a}]; memcpy(&t_, &c->x[{b}], {n}); c->x[{d}] = t_; }}"));
    } else if is_x(f, 0) && is_x(f, 1) {
        let (d, s) = (f.xmm(0)?, f.xmm(1)?);
        f.emit(format!("memcpy(&c->x[{d}], &c->x[{s}], {n});"));
    } else if is_x(f, 0) {
        let d = f.xmm(0)?;
        let a = f.addr()?;
        f.emit(format!("c->x[{d}] = XLD({a}, {n});"));
    } else {
        let s = format!("c->x[{}]", f.xmm(1)?);
        store_x(f, &s, n)?;
    }
    Ok(())
}

fn movss(f: &mut Func, _m: &str) -> R<()> { movs(f, 4) }
pub fn movsd(f: &mut Func, _m: &str) -> R<()> { movs(f, 8) }

fn movdq(f: &mut Func, m: &str) -> R<()> {
    let n = if m.ends_with("MOVD") { 4 } else { 8 };
    if is_x(f, 0) {
        if is_x(f, 1) {
            let (s, d) = (f.xmm(1)?, f.xmm(0)?);
            f.emit(format!("{{ XMM t_ = {{0}}; t_.q[0] = c->x[{s}].q[0]; c->x[{d}] = t_; }}"));
        } else if f.ins.op_kind(1) == OpKind::Memory {
            let d = f.xmm(0)?;
            let a = f.addr()?;
            f.emit(format!("c->x[{d}] = XLD({a}, {n});"));
        } else {
            let v = f.rd(1, None)?;
            let d = f.xmm(0)?;
            f.emit(format!("{{ XMM t_ = {{0}}; t_.q[0] = {v} & {}; c->x[{d}] = t_; }}", mask(n)));
        }
    } else {
        let v = format!("c->x[{}].q[0]", f.xmm(1)?);
        if f.ins.op_kind(0) == OpKind::Memory {
            let a = f.addr()?;
            f.emit(format!("ST{}({a}, {v});", n * 8));
        } else {
            let w = if n == 8 { v } else { format!("(uint32_t){v}") };
            f.wr(0, &w)?;
        }
    }
    Ok(())
}

fn movlh(f: &mut Func, m: &str) -> R<()> {
    let lane = if m.as_bytes()[3] == b'H' { 1 } else { 0 };
    if is_x(f, 0) {
        let d = f.xmm(0)?;
        let a = f.addr()?;
        f.emit(format!("c->x[{d}].q[{lane}] = LD64({a});"));
    } else {
        let a = f.addr()?;
        let s = f.xmm(1)?;
        f.emit(format!("ST64({a}, c->x[{s}].q[{lane}]);"));
    }
    Ok(())
}

fn movhlps(f: &mut Func, _m: &str) -> R<()> {
    let (d, s) = (f.xmm(0)?, f.xmm(1)?);
    f.emit(format!("c->x[{d}].q[0] = c->x[{s}].q[1];"));
    Ok(())
}

fn movlhps(f: &mut Func, _m: &str) -> R<()> {
    let (d, s) = (f.xmm(0)?, f.xmm(1)?);
    f.emit(format!("c->x[{d}].q[1] = c->x[{s}].q[0];"));
    Ok(())
}

fn movmsk(f: &mut Func, m: &str) -> R<()> {
    let name = m.trim_start_matches('V');
    let v = format!("x_{name}(c->x[{}])", f.xmm(1)?);
    f.wr(0, &v)
}

fn cvtsi2(f: &mut Func, m: &str) -> R<()> {
    let src = if f.ins.op_count() == 2 { 1 } else { 2 };
    let n = f.size(src)?;
    let v = format!("(int64_t)(int{}_t){}", n * 8, f.rd(src, None)?);
    let d = f.xmm(0)?;
    if f.ins.op_count() == 3 {
        let s = f.xmm(1)?;
        f.emit(format!("c->x[{d}] = c->x[{s}];"));
    }
    if m.ends_with("SS") {
        f.emit(format!("c->x[{d}].f[0] = (float)({v});"));
    } else {
        f.emit(format!("c->x[{d}].g[0] = (double)({v});"));
    }
    Ok(())
}

fn cvt2si(f: &mut Func, m: &str) -> R<()> {
    let n = f.size(0)?;
    let sd = m.contains("SD2");
    let src = f.xsrc(1, Some(if sd { 8 } else { 4 }))?;
    let lane = if sd { format!("({src}).g[0]") } else { format!("({src}).f[0]") };
    let fname = if m.contains("CVTT") { "CVTT" } else { "CVTR" };
    f.wr(0, &format!("{fname}{}((double){lane})", n * 8))
}

fn ucomiss(f: &mut Func, _m: &str) -> R<()> {
    let d = f.xmm(0)?;
    let s = f.xsrc(1, Some(4))?;
    f.emit(format!("rt_ucomi(&F, c->x[{d}].f[0], ({s}).f[0]);"));
    Ok(())
}

fn ucomisd(f: &mut Func, _m: &str) -> R<()> {
    let d = f.xmm(0)?;
    let s = f.xsrc(1, Some(8))?;
    f.emit(format!("rt_ucomi(&F, c->x[{d}].g[0], ({s}).g[0]);"));
    Ok(())
}

fn pextr(f: &mut Func, m: &str) -> R<()> {
    let n: u64 = match m.as_bytes()[m.len() - 1] { b'B' => 1, b'W' => 2, b'D' => 4, b'Q' => 8, _ => 4 };
    let imm = f.ins.immediate(2);
    let lanes = 16 / n;
    let v = format!("XLANE{}(c->x[{}], {})", n * 8, f.xmm(1)?, imm % lanes);
    if f.ins.op_kind(0) == OpKind::Memory {
        let a = f.addr()?;
        f.emit(format!("ST{}({a}, {v});", n * 8));
        Ok(())
    } else {
        f.wr(0, &v)
    }
}

fn pinsr(f: &mut Func, m: &str) -> R<()> {
    let n: u64 = match m.as_bytes()[m.len() - 1] { b'B' => 1, b'W' => 2, b'D' => 4, _ => 8 };
    let imm = f.ins.immediate(2) % (16 / n);
    let v = if f.ins.op_kind(1) == OpKind::Memory { format!("LD{}({})", n * 8, f.addr()?) } else { f.rd(1, None)? };
    let d = f.xmm(0)?;
    f.emit(format!("XSETLANE{}(c->x[{d}], {imm}, {v});", n * 8));
    Ok(())
}

fn ptest(f: &mut Func, _m: &str) -> R<()> {
    let d = f.xmm(0)?;
    let s = f.xsrc(1, Some(16))?;
    f.emit(format!("rt_ptest(&F, c->x[{d}], {s});"));
    Ok(())
}

fn pcmpstr(f: &mut Func, m: &str) -> R<()> {
    let expl = if m.contains("ESTR") { 1 } else { 0 };
    let maskm = if m.ends_with('M') { 1 } else { 0 };
    let w = f.ins.op_code().operand_size() == 64;
    let (la, lb) = if w { ("R(0)", "R(2)") } else { ("(int64_t)(int32_t)R(0)", "(int64_t)(int32_t)R(2)") };
    let d = f.xmm(0)?;
    let s = f.xsrc(1, Some(16))?;
    let call = format!("rt_pcmpstr(&F, &c->x[0], c->x[{d}], {s}, {}, {la}, {lb}, {expl}, {maskm})", f.ins.immediate(2) & 0xFF);
    if maskm == 1 {
        f.emit(format!("{call};"));
    } else {
        f.emit(format!("R(1) = {call};"));
    }
    Ok(())
}

fn crc32(f: &mut Func, _m: &str) -> R<()> {
    let n = f.size(1)?;
    let v = format!("rt_crc32({}, {}, {n})", f.rd(0, None)?, f.rd(1, None)?);
    f.wr(0, &v)
}

fn ldmxcsr(f: &mut Func, _m: &str) -> R<()> {
    let a = f.addr()?;
    f.emit(format!("c->mxcsr = (uint32_t)LD32({a});"));
    Ok(())
}

fn stmxcsr(f: &mut Func, _m: &str) -> R<()> {
    let a = f.addr()?;
    f.emit(format!("ST32({a}, c->mxcsr);"));
    Ok(())
}

fn movnti(f: &mut Func, _m: &str) -> R<()> {
    let v = f.rd(1, None)?;
    f.wr(0, &v)
}

fn blendv(f: &mut Func, m: &str) -> R<()> {
    let src = if f.ins.op_kind(1) == OpKind::Memory { format!("XLD({}, 16)", f.addr()?) } else { format!("c->x[{}]", f.xmm(1)?) };
    let d = f.xmm(0)?;
    f.emit(format!("x_{m}(&c->x[{d}], {src}, c->x[0]);"));
    Ok(())
}

fn vzu(_f: &mut Func, _m: &str) -> R<()> {
    Ok(())
}

/// MMX (UE2-era game code, Bink, Pixomatic, Vorbis): the eight 64-bit registers live in c->mm. Moves are done directly;
/// arithmetic runs sse.h's helper for the same instruction on the values widened to 128 bits (the low 64 bits of
/// each result are the MMX result), with the layout fixed up where the 64-bit form differs: high unpacks take the
/// upper halves first, and packs join the two packed low halves
fn mmx(f: &mut Func, m: &str) -> R<()> {
    let ins = f.ins;
    if m == "FEMMS" || m == "EMMS" {
        return Ok(());
    }
    // a 64-bit (or 32-bit) source: an MMX register, memory, or for MOVD a general register
    let src64 = |f: &mut Func, i: u32| -> R<String> {
        if let Some(r) = mm_reg(f, i) {
            return Ok(format!("c->mm[{r}]"));
        }
        if f.ins.op_kind(i) == OpKind::Memory {
            let a = f.addr()?;
            return Ok(match f.ins.memory_size().size() { 4 => format!("(uint64_t)LD32({a})"), _ => format!("LD64({a})") });
        }
        un("mmx source")
    };
    match m {
        "MOVD" => {
            if let Some(d) = mm_reg(f, 0) {
                let v = if ins.op_kind(1) == OpKind::Memory { format!("(uint64_t)LD32({})", f.addr()?) } else { format!("(({}) & 0xFFFFFFFFull)", f.rd(1, None)?) };
                f.emit(format!("c->mm[{d}] = {v};"));
            } else {
                let s = mm_reg(f, 1).ok_or(Unsup("movd".into()))?;
                if ins.op_kind(0) == OpKind::Memory {
                    let a = f.addr()?;
                    f.emit(format!("ST32({a}, (uint32_t)c->mm[{s}]);"));
                } else {
                    f.wr(0, &format!("(uint32_t)c->mm[{s}]"))?;
                }
            }
            return Ok(());
        }
        "MOVQ" | "MOVNTQ" => {
            if let Some(d) = mm_reg(f, 0) {
                let v = if is_x(f, 1) { format!("c->x[{}].q[0]", f.xmm(1)?) } else if ins.op_kind(1) == OpKind::Register && mm_reg(f, 1).is_none() { f.rd(1, None)? } else { src64(f, 1)? };
                f.emit(format!("c->mm[{d}] = {v};"));
            } else {
                let s = mm_reg(f, 1).ok_or(Unsup("movq".into()))?;
                if ins.op_kind(0) == OpKind::Memory {
                    let a = f.addr()?;
                    f.emit(format!("ST64({a}, c->mm[{s}]);"));
                } else if is_x(f, 0) {
                    let d = f.xmm(0)?;
                    f.emit(format!("{{ XMM t_ = {{0}}; t_.q[0] = c->mm[{s}]; c->x[{d}] = t_; }}"));
                } else {
                    f.wr(0, &format!("c->mm[{s}]"))?;
                }
            }
            return Ok(());
        }
        "MOVQ2DQ" => {
            let (d, s) = (f.xmm(0)?, mm_reg(f, 1).ok_or(Unsup("movq2dq".into()))?);
            f.emit(format!("{{ XMM t_ = {{0}}; t_.q[0] = c->mm[{s}]; c->x[{d}] = t_; }}"));
            return Ok(());
        }
        "MOVDQ2Q" => {
            let (d, s) = (mm_reg(f, 0).ok_or(Unsup("movdq2q".into()))?, f.xmm(1)?);
            f.emit(format!("c->mm[{d}] = c->x[{s}].q[0];"));
            return Ok(());
        }
        "PMOVMSKB" => {
            let s = mm_reg(f, 1).ok_or(Unsup("pmovmskb".into()))?;
            // the top bit of each byte, gathered with shifts (MSVC's C has no statement expressions)
            let bits: Vec<String> = (0..8).map(|i| format!("(((c->mm[{s}] >> {}) & 1) << {i})", 8 * i + 7)).collect();
            f.wr(0, &format!("(uint32_t)({})", bits.join(" | ")))?;
            return Ok(());
        }
        "PEXTRW" => {
            let s = mm_reg(f, 1).ok_or(Unsup("pextrw".into()))?;
            f.wr(0, &format!("(uint32_t)((c->mm[{s}] >> {}) & 0xFFFF)", 16 * (ins.immediate(2) & 3)))?;
            return Ok(());
        }
        "PINSRW" => {
            let d = mm_reg(f, 0).ok_or(Unsup("pinsrw".into()))?;
            let v = if ins.op_kind(1) == OpKind::Memory { format!("(uint64_t)LD16({})", f.addr()?) } else { format!("(({}) & 0xFFFFull)", f.rd(1, None)?) };
            let sh = 16 * (ins.immediate(2) & 3);
            f.emit(format!("c->mm[{d}] = (c->mm[{d}] & ~(0xFFFFull << {sh})) | ({v} << {sh});"));
            return Ok(());
        }
        // conversions between two packed floats in an xmm register and two int32 in an MMX register
        "CVTPS2PI" | "CVTTPS2PI" | "CVTPD2PI" | "CVTTPD2PI" => {
            let d = mm_reg(f, 0).ok_or(Unsup("cvt2pi".into()))?;
            let src = if is_x(f, 1) { format!("c->x[{}]", f.xmm(1)?) } else { format!("XLD({}, {})", f.addr()?, ins.memory_size().size()) };
            let helper = match m { "CVTPS2PI" => "CVTPS2DQ", "CVTTPS2PI" => "CVTTPS2DQ", "CVTPD2PI" => "CVTPD2DQ", _ => "CVTTPD2DQ" };
            if !f.c.generic.contains(helper) {
                return un("no helper");
            }
            f.emit(format!("{{ XMM t_ = {{0}}; x_{helper}(&t_, {src}); c->mm[{d}] = t_.q[0]; }}"));
            return Ok(());
        }
        "CVTPI2PS" | "CVTPI2PD" => {
            let d = f.xmm(0)?;
            let v = src64(f, 1)?;
            if m == "CVTPI2PS" {
                f.emit(format!("{{ uint64_t v_ = {v}; c->x[{d}].f[0] = (float)(int32_t)v_; c->x[{d}].f[1] = (float)(int32_t)(v_ >> 32); }}"));
            } else {
                f.emit(format!("{{ uint64_t v_ = {v}; c->x[{d}].g[0] = (double)(int32_t)v_; c->x[{d}].g[1] = (double)(int32_t)(v_ >> 32); }}"));
            }
            return Ok(());
        }
        _ => {}
    }
    // the rest: dst mm, src mm/m64 (or an immediate shift count), through the SSE helper of the same name
    let d = mm_reg(f, 0).ok_or(Unsup(format!("mmx {m} dst")))?;
    let last = ins.op_count() - 1;
    let imm = is_imm(ins.op_kind(last));
    let name = match m { "PSHUFW" => "PSHUFLW", "PUNPCKHBW" => "PUNPCKLBW", "PUNPCKHWD" => "PUNPCKLWD", "PUNPCKHDQ" => "PUNPCKLDQ", x => x };
    if !f.c.generic.contains(name) {
        return un("no mmx helper");
    }
    if imm && SHIFTS.contains(&name) {
        f.emit(format!("{{ XMM t_ = {{0}}; t_.q[0] = c->mm[{d}]; x_{name}(&t_, immx({})); c->mm[{d}] = t_.q[0]; }}", ins.immediate(last) & 0xFF));
        return Ok(());
    }
    let src = if m == "PSHUFW" { src64(f, 1)? } else { src64(f, if imm { last - 1 } else { last })? };
    let high = m.starts_with("PUNPCKH");
    let (a, b) = if high { (format!("(c->mm[{d}] >> 32)"), format!("(({src}) >> 32)")) } else { (format!("c->mm[{d}]"), src.clone()) };
    let res = if m.starts_with("PACK") { "(t_.q[0] & 0xFFFFFFFFull) | (t_.q[1] << 32)".to_string() } else { "t_.q[0]".to_string() };
    if m == "PSHUFW" {
        f.emit(format!("{{ XMM t_ = {{0}}; XMM s_ = {{0}}; s_.q[0] = {src}; x_{name}(&t_, s_, {}); c->mm[{d}] = t_.q[0]; }}", ins.immediate(last) & 0xFF));
        return Ok(());
    }
    let immarg = if imm { format!(", {}", ins.immediate(last) & 0xFF) } else { String::new() };
    f.emit(format!("{{ XMM t_ = {{0}}; XMM s_ = {{0}}; t_.q[0] = {a}; s_.q[0] = {b}; x_{name}(&t_, s_{immarg}); c->mm[{d}] = {res}; }}"));
    Ok(())
}

fn generic(f: &mut Func, m: &str) -> R<()> {
    let ins = f.ins;
    let name: &str = if m.starts_with('V') && f.c.generic.contains(&m[1..]) { &m[1..] } else { m };
    if !f.c.generic.contains(name) {
        return un("no helper");
    }
    if !is_x(f, 0) {
        return un("non-xmm dst");
    }
    let last = ins.op_count() - 1;
    let imm = is_imm(ins.op_kind(last));
    let nops = ins.op_count() - if imm { 1 } else { 0 };
    let immarg = if imm { format!(", {}", ins.immediate(last) & 0xFF) } else { String::new() };
    let src_i = nops.wrapping_sub(1);
    let sk = if nops >= 1 { ins.op_kind(src_i) } else { OpKind::Register };
    let src = if nops >= 1 && sk == OpKind::Memory {
        format!("XLD({}, {})", f.addr()?, ins.memory_size().size())
    } else if nops >= 1 && sk == OpKind::Register && is_x(f, src_i) {
        format!("c->x[{}]", f.xmm(src_i)?)
    } else if (nops >= 1 && is_imm(sk)) || nops == 1 {
        "c->x[0]".to_string()
    } else {
        return un("src");
    };
    let d = f.xmm(0)?;
    if imm && SHIFTS.contains(&name) {
        let srcx = if nops == 2 { format!("c->x[{}]", f.xmm(1)?) } else { format!("c->x[{d}]") };
        f.emit(format!("{{ XMM t_ = {srcx}; x_{name}(&t_, immx({})); c->x[{d}] = t_; }}", ins.immediate(last) & 0xFF));
        return Ok(());
    }
    if name == "PSLLDQ" || name == "PSRLDQ" {
        let srcx = if nops == 2 { format!("c->x[{}]", f.xmm(1)?) } else { format!("c->x[{d}]") };
        f.emit(format!("x_{name}(&c->x[{d}], {srcx}{immarg});"));
        return Ok(());
    }
    if m.starts_with('V') && nops == 3 {
        let a = f.xmm(1)?;
        f.emit(format!("{{ XMM t_ = c->x[{a}]; x_{name}(&t_, {src}{immarg}); c->x[{d}] = t_; }}"));
    } else if m.starts_with('V') && nops == 4 {
        let a = f.xmm(1)?;
        let b = f.xmm(3)?;
        f.emit(format!("{{ XMM t_ = c->x[{a}]; XMM s_ = {src}; x_{name}(&t_, s_, c->x[{b}]); c->x[{d}] = t_; }}"));
    } else if nops == 1 {
        f.emit(format!("x_{name}(&c->x[{d}], c->x[{d}]{immarg});"));
    } else {
        f.emit(format!("x_{name}(&c->x[{d}], {src}{immarg});"));
    }
    let _ = h(0);
    Ok(())
}
