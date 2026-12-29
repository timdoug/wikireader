//===- C33.cpp ------------------------------------------------------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The Seiko Epson S1C33.  Instructions are 16-bit words; a 32-bit value is
// split over two ext words and the instruction: H (bits 31:19), M (18:6), L
// (5:0, the instruction's bits 9:4).  A PC-relative displacement counts from
// the final word of a branch or call: the RH on its first ext word sees the
// target 4 bytes further, the RM on the word before the final one 2 bytes,
// and the 32-bit split is bits 31:22 (imm13 bits 12:3), 21:9, 8:1.  DH/DL
// split a 26-bit offset from __dp.  The arithmetic is binutils'
// bfd/elf32-c33.c, and neither linker relaxes.
//
// FDPIC: the text and data segments of each module, the executable and
// every shared library, load independently.  The code reaches data through
// %r15, __dp, the start of the data segment, where a dynamic module's
// .got.plt starts: its first two words are ld.so's lazy resolver's
// descriptor.  A function pointer is the address of a descriptor {entry,
// %r15}.  Every word holding an address of an executable is listed in
// .rofixup, which the start code walks to relocate them, with __dp's own
// address as the last entry; a shared library's get R_C33_RELATIVE.  A
// call to another module goes through a .plt entry, which loads the
// callee's descriptor from .got.plt; until ld.so binds it, the descriptor
// points at the entry's lazy stub.  The formats are bfd/elf32-c33.c's.
//
// C33 Linux ELF, for the extended core with an MMU: ordinary modules, loaded
// whole. A function computes __dp itself, the start of the first writable
// segment, and reaches any symbol of the module at a 32-bit offset from
// there (DPH/DPM/DPL) and the writable data at a 26-bit one (DH/DL). A
// function pointer is an entry address, a .got.plt slot one word with an
// R_C33_JMP_SLOT, and a word in data a symbolic or relative relocation. A
// call with one ext word to a target more than 2 MB away goes through a thunk.
//
//===----------------------------------------------------------------------===//

#include "InputFiles.h"
#include "OutputSections.h"
#include "RelocScan.h"
#include "Symbols.h"
#include "SymbolTable.h"
#include "SyntheticSections.h"
#include "Target.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/BinaryFormat/ELF.h"
#include "llvm/Support/Endian.h"

using namespace llvm;
using namespace llvm::object;
using namespace llvm::support::endian;
using namespace llvm::ELF;
using namespace lld;
using namespace lld::elf;

namespace {
// The descriptors of the module's own functions whose addresses are taken
// and that no other module can preempt: {entry, __dp}.
class C33FuncDescSection final : public SyntheticSection {
public:
  C33FuncDescSection(Ctx &ctx)
      : SyntheticSection(ctx, ".got", SHT_PROGBITS, SHF_ALLOC | SHF_WRITE, 8) {}
  size_t getSize() const override { return 8 * funcs.size(); }
  bool isNeeded() const override { return !funcs.empty(); }
  void writeTo(uint8_t *buf) override;

  SmallVector<Symbol *, 0> funcs;
  // A function's descriptor, as a symbol in this section.
  DenseMap<Symbol *, Defined *> descs;
};

// The addresses of the words the start code relocates, then __dp's.
class C33RofixupSection final : public SyntheticSection {
public:
  C33RofixupSection(Ctx &ctx)
      : SyntheticSection(ctx, ".rofixup", SHT_PROGBITS, SHF_ALLOC, 4) {}
  size_t getSize() const override { return 4 * (words.size() + 1); }
  void writeTo(uint8_t *buf) override;

  SmallVector<std::pair<InputSectionBase *, uint64_t>, 0> words;
};

class C33 final : public TargetInfo {
public:
  C33(Ctx &);
  uint32_t calcEFlags() const override;
  void initTargetSpecificSections() override;
  void scanSection(InputSectionBase &sec, unsigned shard) override;
  template <class ELFT, class RelTy>
  void scanSectionImpl(InputSectionBase &sec, Relocs<RelTy> rels,
                       unsigned shard);
  void finalizeRelocScan() override;
  void writeGotPlt(uint8_t *buf, const Symbol &s) const override;
  int64_t getImplicitAddend(const uint8_t *buf, RelType type) const override;
  void writePltHeader(uint8_t *buf) const override;
  void writePlt(uint8_t *buf, const Symbol &sym,
                uint64_t pltEntryAddr) const override;
  RelExpr getRelExpr(RelType type, const Symbol &s,
                     const uint8_t *loc) const override;
  RelType getDynRel(RelType type) const override;
  void relocate(uint8_t *loc, const Relocation &rel,
                uint64_t val) const override;
  bool needsThunk(RelExpr expr, RelType type, const InputFile *file,
                  uint64_t branchAddr, const Symbol &s,
                  int64_t a) const override;
  bool inBranchRange(RelType type, uint64_t src, uint64_t dst) const override;
  uint32_t getThunkSectionSpacing() const override;

private:
  void finalizeTlsWord(InputSectionBase &sec, Relocation &r);
  uint64_t dataPointer(uint8_t *loc, const Relocation &rel) const;
  Defined *defineHidden(StringRef name, SectionBase *sec, uint64_t value);
  void ownWord(InputSectionBase &sec, uint64_t offset, Symbol &sym,
               int64_t addend, RelType type);

  std::unique_ptr<C33FuncDescSection> funcDescs;
  std::unique_ptr<C33RofixupSection> rofixup;
  Defined *rofixupEnd = nullptr;
};
} // namespace

static uint64_t dpAddress(Ctx &ctx) {
  Symbol *dp = ctx.symtab->find("__dp");
  return dp && dp->isDefined() ? dp->getVA(ctx) : 0;
}

void C33FuncDescSection::writeTo(uint8_t *buf) {
  uint64_t dp = dpAddress(ctx);
  for (Symbol *f : funcs) {
    write32le(buf, f->getVA(ctx));
    write32le(buf + 4, dp);
    buf += 8;
  }
}

void C33RofixupSection::writeTo(uint8_t *buf) {
  SmallVector<uint32_t, 0> addrs;
  addrs.reserve(words.size());
  for (auto [sec, off] : words)
    addrs.push_back(sec->getVA(off));
  llvm::sort(addrs);
  for (uint32_t a : addrs) {
    write32le(buf, a);
    buf += 4;
  }
  Symbol *dp = ctx.symtab->find("__dp");
  write32le(buf, dp->getVA(ctx));
}

// A linker-defined symbol referenced by the start code, or __dp.
Defined *C33::defineHidden(StringRef name, SectionBase *sec, uint64_t value) {
  Symbol *s = ctx.symtab->addSymbol(Undefined{ctx.internalFile, name,
                                              STB_GLOBAL, STV_HIDDEN, STT_NOTYPE});
  if (s->isDefined()) {
    Err(ctx) << s->file << " cannot redefine linker-defined symbol '" << name
             << "'";
    return nullptr;
  }
  ctx.synthesizedSymbols.push_back(s);
  s->resolve(ctx, Defined{ctx, ctx.internalFile, StringRef(), STB_GLOBAL,
                          STV_HIDDEN, STT_NOTYPE, value, 0, sec});
  s->isUsedInRegularObj = true;
  return cast<Defined>(s);
}

void C33::initTargetSpecificSections() {
  // A relocatable link (-r) leaves the module's load-time words to the
  // final link.
  if (ctx.arg.relocatable)
    return;
  if (ctx.arg.c33Linux) {
    // Writer moves it to the start of the data segment. A module without
    // one still has offsets from it.
    Symbol *dp = ctx.symtab->find("__dp");
    if (!dp || !dp->isDefined())
      defineHidden("__dp", ctx.out.elfHeader.get(), 0);
    return;
  }
  if (!ctx.arg.c33Fdpic)
    return;
  if (ctx.arg.pie) {
    Err(ctx) << "C33 FDPIC: an executable loads anywhere as it is; drop -pie";
    return;
  }
  funcDescs = std::make_unique<C33FuncDescSection>(ctx);
  rofixup = std::make_unique<C33RofixupSection>(ctx);
  ctx.inputSections.push_back(funcDescs.get());
  ctx.inputSections.push_back(rofixup.get());
  // __dp is moved to the start of the data segment by Writer.
  defineHidden("__dp", funcDescs.get(), 0);
  defineHidden("__ROFIXUP_LIST__", rofixup.get(), 0);
  rofixupEnd = defineHidden("__ROFIXUP_END__", rofixup.get(), 0);
}

// The scan leaves the words the loader fills, R_C33_32, R_C33_FUNCDESC
// and the TLS words, to finalizeRelocScan, which sees them in input order
// and so lays out .got and .rofixup deterministically.  Calls take a .plt
// entry when the callee is preemptible.  %r15-relative and absolute ext
// words are link-time values.
template <class ELFT, class RelTy>
void C33::scanSectionImpl(InputSectionBase &sec, Relocs<RelTy> rels,
                          unsigned shard) {
  RelocScan rs(ctx, &sec, shard);
  sec.relocations.reserve(rels.size());
  for (auto it = rels.begin(); it != rels.end(); ++it) {
    const RelTy &rel = *it;
    uint32_t symIdx = rel.getSymbol(false);
    Symbol &sym = sec.getFile<ELFT>()->getSymbol(symIdx);
    uint64_t offset = rel.r_offset;
    RelType type = rel.getType(false);
    if (sym.isUndefined() && symIdx != 0 &&
        rs.maybeReportUndefined(cast<Undefined>(sym), offset))
      continue;
    int64_t addend = rs.getAddend<ELFT>(rel, type);
    if (ctx.arg.c33Linux) {
      switch (type) {
      case R_C33_32:
      case R_C33_H:
      case R_C33_M:
      case R_C33_L:
      case R_C33_AH:
      case R_C33_AL:
        rs.process(R_ABS, type, offset, sym, addend);
        continue;
      case R_C33_RM:
      case R_C33_RL: {
        // The one-ext forms get separate types, for needsThunk.
        ArrayRef<uint8_t> buf = sec.content();
        auto ext = [&](uint64_t off) {
          return off + 2 <= buf.size() &&
                 (read16le(buf.data() + off) & 0xe000) == 0xc000;
        };
        uint64_t first = type == R_C33_RM ? offset : offset - 2;
        if (first <= offset && ext(first) && !(first >= 2 && ext(first - 2)))
          type = type == R_C33_RM ? R_C33_S_RM : R_C33_S_RL;
        break;
      }
      default:
        break;
      }
    }
    switch (type) {
    case R_C33_NONE:
      continue;
    case R_C33_32:
    case R_C33_FUNCDESC:
    case R_C33_TLS_DTPMOD32:
    case R_C33_TLS_DTPREL32:
    case R_C33_TLS_TPREL32:
    case R_C33_TLS_LE32:
      sec.addReloc({R_ABS, type, offset, addend, &sym});
      continue;
    case R_C33_RH:
    case R_C33_RM:
    case R_C33_RL:
    case R_C33_S_RH:
    case R_C33_S_RM:
    case R_C33_S_RL:
    case R_C33_JP:
      rs.processR_PLT_PC(type, offset, addend, sym);
      continue;
    case R_C33_DH:
    case R_C33_DL:
    case R_C33_DPH:
    case R_C33_DPM:
    case R_C33_DPL:
    case R_C33_DPREL32:
      if (sym.isPreemptible) {
        auto diag = Err(ctx);
        diag << sec.getObjMsg(offset) << ": " << &sym
             << " may be in another module, out of %r15's reach";
        continue;
      }
      [[fallthrough]];
    case R_C33_H:
    case R_C33_M:
    case R_C33_L:
    case R_C33_AH:
    case R_C33_AL:
      sec.addReloc({R_ABS, type, offset, addend, &sym});
      continue;
    default:
      rs.process(getRelExpr(type, sym, sec.content().data() + offset), type,
                 offset, sym, addend);
    }
  }
}

void C33::scanSection(InputSectionBase &sec, unsigned shard) {
  if (ctx.arg.c33Fdpic || ctx.arg.c33Linux)
    elf::scanSection1<C33, ELF32LE>(*this, sec, shard);
  else
    TargetInfo::scanSection(sec, shard);
}

// A word that holds an address of this module: listed in .rofixup in an
// executable, an R_C33_RELATIVE in a shared library, and in a dynamic
// executable's TLS image too, which ld.so copies before the start code
// runs.
void C33::ownWord(InputSectionBase &sec, uint64_t offset, Symbol &sym,
                  int64_t addend, RelType type) {
  if (!ctx.arg.shared && !(ctx.hasDynsym && (sec.flags & SHF_TLS)))
    rofixup->words.push_back({&sec, offset});
  else
    ctx.in.relaDyn->addRelativeReloc(R_C33_RELATIVE, sec, offset, sym, addend,
                                     type, R_ABS);
}

// Report a word the loader fills in a read-only section.
static bool isReadOnly(Ctx &ctx, InputSectionBase &sec, uint64_t offset) {
  if (sec.flags & SHF_WRITE)
    return false;
  Err(ctx) << sec.getObjMsg(offset)
           << ": a word the loader fills in a read-only section";
  return true;
}

// The dynamic relocation for a word in a writable section. FDPIC modules use
// finalizeRelocScan() instead.
RelType C33::getDynRel(RelType type) const {
  return ctx.arg.c33Linux && type == R_C33_32 ? type : R_C33_NONE;
}

// Decide a TLS word: a link-time offset or module index, or a dynamic
// relocation.
void C33::finalizeTlsWord(InputSectionBase &sec, Relocation &r) {
  Symbol &sym = *r.sym;
  bool preemptible = sym.isPreemptible;
  RelocationBaseSection &relaDyn = *ctx.in.relaDyn;
  switch (r.type) {
  case R_C33_TLS_LE32:
    if (ctx.arg.shared)
      Err(ctx) << sec.getObjMsg(r.offset)
               << ": local-exec TLS in a shared library";
    r.expr = R_TPREL;
    return;
  case R_C33_TLS_TPREL32:
    if (!ctx.arg.shared && !preemptible) {
      r.expr = R_TPREL;
      return;
    }
    if (ctx.arg.c33Linux && ctx.arg.shared)
      ctx.hasTlsIe.store(true, std::memory_order_relaxed);
    if (!isReadOnly(ctx, sec, r.offset))
      relaDyn.addAddendOnlyRelocIfNonPreemptible(R_C33_TLS_TPREL32, sec,
                                                 r.offset, sym, r.type);
    r.expr = R_ADDEND;
    return;
  case R_C33_TLS_DTPREL32:
    if (!preemptible) {
      r.expr = R_DTPREL;
      return;
    }
    if (!isReadOnly(ctx, sec, r.offset))
      relaDyn.addSymbolReloc(R_C33_TLS_DTPREL32, sec, r.offset, sym, r.addend);
    r.expr = R_ADDEND;
    return;
  case R_C33_TLS_DTPMOD32:
    // The TLS block of an executable is module 1.
    if (!ctx.arg.shared && !preemptible)
      return;
    if (!isReadOnly(ctx, sec, r.offset)) {
      if (preemptible)
        relaDyn.addSymbolReloc(R_C33_TLS_DTPMOD32, sec, r.offset, sym);
      else
        relaDyn.addReloc({R_C33_TLS_DTPMOD32, &sec, r.offset});
    }
    r.expr = R_ADDEND;
    return;
  default:
    return;
  }
}

// Decide each load-time word: plain, an address of this module, or a
// dynamic relocation against a symbol of another; and give each of this
// module's functions whose address is taken a descriptor.
void C33::finalizeRelocScan() {
  if (ctx.arg.c33Linux && !ctx.arg.relocatable) {
    for (ELFFileBase *file : ctx.objectFiles)
      for (InputSectionBase *sec : file->getSections())
        if (sec && sec->kind() == SectionBase::Regular && sec->isLive() &&
            (sec->flags & SHF_ALLOC))
          for (Relocation &r : sec->relocs())
            finalizeTlsWord(*sec, r);
    return;
  }
  if (!funcDescs)
    return;
  bool dynamic = ctx.hasDynsym;
  // ld.so's two words at __dp, and DT_PLTGOT, in every dynamic module.
  if (dynamic)
    ctx.in.gotPlt->hasGotPltOffRel = true;
  RelocationBaseSection &relaDyn = *ctx.in.relaDyn;
  for (ELFFileBase *file : ctx.objectFiles) {
    for (InputSectionBase *sec : file->getSections()) {
      if (!sec || sec->kind() != SectionBase::Regular || !sec->isLive() ||
          !(sec->flags & SHF_ALLOC))
        continue;
      for (Relocation &r : sec->relocs()) {
        if (r.type != R_C33_32 && r.type != R_C33_FUNCDESC &&
            r.type != R_C33_TLS_DTPMOD32 && r.type != R_C33_TLS_DTPREL32 &&
            r.type != R_C33_TLS_TPREL32 && r.type != R_C33_TLS_LE32)
          continue;
        if (r.type != R_C33_32 && r.type != R_C33_FUNCDESC) {
          finalizeTlsWord(*sec, r);
          continue;
        }
        Symbol &sym = *r.sym;
        bool preemptible = sym.isPreemptible;
        auto readOnly = [&] { return isReadOnly(ctx, *sec, r.offset); };

        // R_C33_32 and R_C33_FUNCDESC.
        if (sym.isUndefined() && !preemptible)
          continue; // An undefined weak symbol is zero.
        // An exported function's canonical descriptor is ld.so's, so that
        // every module's pointer to it compares equal.
        if (preemptible ||
            (r.type == R_C33_FUNCDESC && dynamic && sym.isExported)) {
          if (!readOnly())
            relaDyn.addSymbolReloc(r.type, *sec, r.offset, sym, r.addend);
          r.expr = R_ADDEND;
          continue;
        }
        auto *d = dyn_cast<Defined>(&sym);
        if (r.type == R_C33_32 && (!d || !d->section))
          continue; // Absolute.
        if (readOnly())
          continue;
        if (r.type == R_C33_FUNCDESC) {
          if (r.addend != 0) {
            Err(ctx) << sec->getObjMsg(r.offset)
                     << ": R_C33_FUNCDESC with a nonzero addend";
            continue;
          }
          auto [it, inserted] = funcDescs->descs.try_emplace(&sym, nullptr);
          if (inserted) {
            uint64_t off = 8 * funcDescs->funcs.size();
            funcDescs->funcs.push_back(&sym);
            it->second = makeDefined(ctx, ctx.internalFile, "", STB_LOCAL,
                                     STV_DEFAULT, STT_OBJECT, off, 8,
                                     funcDescs.get());
            // An executable relocates both words itself; ld.so fills a
            // library's from R_C33_FUNCDESC_VALUE, without a symbol, whose
            // addend is the entry point.
            if (ctx.arg.shared) {
              relaDyn.addReloc({R_C33_FUNCDESC_VALUE, funcDescs.get(), off,
                                /*isAgainstSymbol=*/false, sym, 0, R_ABS});
            } else {
              rofixup->words.push_back({funcDescs.get(), off});
              rofixup->words.push_back({funcDescs.get(), off + 4});
            }
          }
          r.sym = it->second;
        }
        ownWord(*sec, r.offset, *r.sym, r.addend, R_C33_32);
      }
    }
  }
  if (rofixupEnd)
    rofixupEnd->value = rofixup->getSize();
}

// The addend in a word, for --check-dynamic-relocations.
int64_t C33::getImplicitAddend(const uint8_t *buf, RelType type) const {
  switch (type) {
  case R_C33_NONE:
    return 0;
  case R_C33_32:
  case R_C33_FUNCDESC:
  case R_C33_FUNCDESC_VALUE:
  case R_C33_RELATIVE:
  case R_C33_TLS_DTPMOD32:
  case R_C33_TLS_DTPREL32:
  case R_C33_TLS_TPREL32:
    return SignExtend64<32>(read32le(buf));
  default:
    InternalErr(ctx, buf) << "cannot read addend for relocation " << type;
    return 0;
  }
}

// Until ld.so binds it, a .plt slot points at its entry's lazy stub, and
// its %r15 word is filled in by ld.so.
// In C33 Linux ELF the one word holds the address of the head of .plt.
void C33::writeGotPlt(uint8_t *buf, const Symbol &s) const {
  if (ctx.arg.c33Linux) {
    write32le(buf, ctx.in.plt->getVA());
    return;
  }
  write32le(buf, s.getPltVA(ctx) + 16);
  write32le(buf + 4, 0);
}

// The head of .plt: into ld.so's resolver, whose descriptor is in the
// first two words of every module's .got.plt, through whichever module's
// %r15 the caller has.
//
//	ld.w	%r14,[%r15]
//	xld.w	%r15,[%r15+4]
//	jp	%r14
//
// In C33 Linux ELF, with the address of a slot in %r15: the offset from
// .got.plt in %r15, and a jump to the resolver, whose address is the third
// word of .got.plt.
//
//	jp.d	.+8
//	ld.w	%r14,%pc
//	.long	.got.plt-.
//	ld.w	%r13,[%r14]
//	add	%r13,%r14
//	sub	%r15,%r13
//	xld.w	%r14,[%r13+8]
//	jp	%r14
void C33::writePltHeader(uint8_t *buf) const {
  if (ctx.arg.c33Linux) {
    static const uint16_t code[] = {0x1f04, 0xa4fe, 0,      0,      0x30ed,
                                    0x22ed, 0x26df, 0xc008, 0x30de, 0x068e};
    for (auto [i, w] : enumerate(code))
      write16le(buf + 2 * i, w);
    write32le(buf + 4, ctx.in.gotPlt->getVA() - (ctx.in.plt->getVA() + 4));
    return;
  }
  write16le(buf, 0x30fe);
  write16le(buf + 2, 0xc004);
  write16le(buf + 4, 0x30ff);
  write16le(buf + 6, 0x068e);
}

// A .plt entry: the descriptor in .got.plt at DOFF from %r15, which is still
// the caller's, then its %r15 and a jump to its entry point; %r14 is not an
// argument register.  Then the lazy stub the descriptor points at until ld.so
// binds it: the entry's offset in .rela.plt in %r13, and a call to the head
// of .plt, whose return address names the module.
//
//	ext	doff_hi(slot)		xld.w	%r13,RELOC_OFFSET
//	ext	doff_lo(slot)		xcall	.plt
//	ld.w	%r14,[%r15]
//	ext	doff_hi(slot+4)
//	ext	doff_lo(slot+4)
//	ld.w	%r15,[%r15]
//	jp	%r14
//	nop
//
// In C33 Linux ELF the slot is reached from %pc:
//
//	jp.d	.+8
//	ld.w	%r14,%pc
//	.long	slot-.
//	ld.w	%r15,[%r14]
//	add	%r15,%r14
//	ld.w	%r14,[%r15]
//	jp	%r14
void C33::writePlt(uint8_t *buf, const Symbol &sym,
                   uint64_t pltEntryAddr) const {
  if (ctx.arg.c33Linux) {
    static const uint16_t code[] = {0x1f04, 0xa4fe, 0,      0,
                                    0x30ef, 0x22ef, 0x30fe, 0x068e};
    for (auto [i, w] : enumerate(code))
      write16le(buf + 2 * i, w);
    write32le(buf + 4, sym.getGotPltVA(ctx) - (pltEntryAddr + 4));
    return;
  }
  uint32_t doff = sym.getGotPltVA(ctx) - dpAddress(ctx);
  write16le(buf, 0xc000 | ((doff >> 13) & 0x1fff));
  write16le(buf + 2, 0xc000 | (doff & 0x1fff));
  write16le(buf + 4, 0x30fe);
  doff += 4;
  write16le(buf + 6, 0xc000 | ((doff >> 13) & 0x1fff));
  write16le(buf + 8, 0xc000 | (doff & 0x1fff));
  write16le(buf + 10, 0x30ff);
  write16le(buf + 12, 0x068e);
  write16le(buf + 14, 0x0000);
  uint32_t relOff = sym.getPltIdx(ctx) * sizeof(ELF32LE::Rela);
  write16le(buf + 16, 0xc000 | ((relOff >> 19) & 0x1fff));
  write16le(buf + 18, 0xc000 | ((relOff >> 6) & 0x1fff));
  write16le(buf + 20, 0x6c0d | ((relOff & 0x3f) << 4));
  // From the call, the stub's last word.
  uint32_t disp = ctx.in.plt->getVA() - (pltEntryAddr + 16 + 10);
  write16le(buf + 22, 0xc000 | ((disp >> 19) & 0x1ff8));
  write16le(buf + 24, 0xc000 | ((disp >> 9) & 0x1fff));
  write16le(buf + 26, 0x1c00 | ((disp >> 1) & 0xff));
}

C33::C33(Ctx &ctx) : TargetInfo(ctx) {
  // brk
  trapInstr = {0x00, 0x04, 0x00, 0x04};
  defaultImageBase = 0;
  symbolicRel = R_C33_32;
  relativeRel = R_C33_RELATIVE;
  pltRel = R_C33_FUNCDESC_VALUE;
  tlsModuleIndexRel = R_C33_TLS_DTPMOD32;
  tlsOffsetRel = R_C33_TLS_DTPREL32;
  tlsGotRel = R_C33_TLS_TPREL32;
  // A .got.plt slot is a descriptor, after ld.so's 16-byte header.
  gotEntrySize = 8;
  gotPltHeaderEntriesNum = 2;
  pltHeaderSize = 8;
  pltEntrySize = 28;
  ipltEntrySize = 28;
  if (ctx.arg.c33Linux) {
    defaultImageBase = 0x10000;
    pltRel = R_C33_JMP_SLOT;
    gotEntrySize = 4;
    gotPltHeaderEntriesNum = 3;
    pltHeaderSize = 20;
    pltEntrySize = 16;
    ipltEntrySize = 16;
    needsThunks = true;
  }
}

// The one-ext form of a branch, jump or call reaches 2 MB either way from
// the final word. Both relocations are measured from there, so that
// they agree.
static uint64_t finalWord(RelType type, uint64_t addr) {
  return type == R_C33_S_RM ? addr + 2 : addr;
}

bool C33::inBranchRange(RelType type, uint64_t src, uint64_t dst) const {
  if (type != R_C33_S_RM && type != R_C33_S_RL)
    return true;
  return isInt<22>(SignExtend64<32>(dst - finalWord(type, src)));
}

bool C33::needsThunk(RelExpr expr, RelType type, const InputFile *file,
                     uint64_t branchAddr, const Symbol &s, int64_t a) const {
  if (type != R_C33_S_RM && type != R_C33_S_RL)
    return false;
  if (s.isUndefined() && !s.isInPlt(ctx))
    return false;
  uint64_t dst = expr == R_PLT_PC ? s.getPltVA(ctx) : s.getVA(ctx, a);
  return !inBranchRange(type, branchAddr, dst);
}

// Thunks this far apart are in reach of every branch between them, with
// room for the thunks themselves.
uint32_t C33::getThunkSectionSpacing() const {
  return ctx.arg.c33Linux ? 0x200000 - 0x10000 : 0;
}

static uint32_t getEFlags(InputFile *f) {
  return cast<ObjFile<ELF32LE>>(f)->getObj().getHeader().e_flags;
}

// The core variant is the top byte of e_flags, and the cores do not mix.
// EF_C33_FDPIC survives only if every input has it.
uint32_t C33::calcEFlags() const {
  std::optional<uint32_t> core;
  uint32_t fdpic = EF_C33_FDPIC;
  for (InputFile *f : ctx.objectFiles) {
    uint32_t flags = getEFlags(f);
    uint32_t c = flags & EF_C33_CORE_MASK;
    if (!core)
      core = c;
    else if (*core != c)
      Err(ctx) << f << ": cannot link objects for different C33 cores";
    fdpic &= flags;
  }
  return core.value_or(0) | fdpic;
}

RelExpr C33::getRelExpr(RelType type, const Symbol &s,
                        const uint8_t *loc) const {
  switch (type) {
  case R_C33_NONE:
    return R_NONE;
  case R_C33_RH:
  case R_C33_RM:
  case R_C33_RL:
  case R_C33_S_RH:
  case R_C33_S_RM:
  case R_C33_S_RL:
  case R_C33_JP:
  case R_C33_REL32:
    return R_PC;
  case R_C33_DPREL32:
    return RE_C33_DPREL;
  // Static executables only: the TLS offsets are link-time constants, and
  // the module index is 1.
  case R_C33_TLS_LE32:
  case R_C33_TLS_TPREL32:
    return R_TPREL;
  case R_C33_TLS_DTPREL32:
    return R_DTPREL;
  default:
    return R_ABS;
  }
}

uint64_t C33::dataPointer(uint8_t *loc, const Relocation &rel) const {
  Symbol *dp = ctx.symtab->find("__dp");
  if (!dp || !dp->isDefined()) {
    Err(ctx) << getErrorLoc(ctx, loc) << rel.type << " is relative to __dp, which is undefined";
    return 0;
  }
  return dp->getVA(ctx);
}

static bool isExtWord(const uint8_t *loc) {
  return (read16le(loc) & 0xe000) == 0xc000;
}

void C33::relocate(uint8_t *loc, const Relocation &rel, uint64_t val) const {
  auto orInto = [&](uint16_t bits) { write16le(loc, read16le(loc) | bits); };
  uint32_t v = val;
  switch (rel.type) {
  case R_C33_32:
  case R_C33_REL32:
  case R_C33_FUNCDESC:
  case R_C33_TLS_LE32:
  case R_C33_TLS_TPREL32:
  case R_C33_TLS_DTPREL32:
    write32le(loc, val);
    break;
  case R_C33_TLS_DTPMOD32:
    write32le(loc, 1);
    break;
  case R_C33_16:
    checkIntUInt(ctx, loc, val, 16, rel);
    write16le(loc, val);
    break;
  case R_C33_8:
    checkIntUInt(ctx, loc, val, 8, rel);
    *loc = val;
    break;
  case R_C33_H:
    orInto((v >> 19) & 0x1fff);
    break;
  case R_C33_M:
    orInto((v >> 6) & 0x1fff);
    break;
  case R_C33_L:
    orInto((v & 0x3f) << 4);
    break;
  case R_C33_AH:
    checkUInt(ctx, loc, val, 26, rel);
    orInto((v >> 13) & 0x1fff);
    break;
  case R_C33_AL:
    if (!isExtWord(loc - 2))
      checkUInt(ctx, loc, val, 13, rel);
    orInto(v & 0x1fff);
    break;
  case R_C33_RH:
  case R_C33_S_RH:
    orInto(((v - 4) >> 19) & 0x1ff8);
    break;
  case R_C33_RM:
  case R_C33_S_RM:
    if (!isExtWord(loc - 2))
      checkInt(ctx, loc, int64_t(val) - 2, 22, rel);
    orInto(((v - 2) >> 9) & 0x1fff);
    break;
  case R_C33_RL:
  case R_C33_S_RL:
  case R_C33_JP:
    checkAlignment(ctx, loc, val, 2, rel);
    // Alone, the 8-bit displacement; after an ext word, its low bits.
    if (!isExtWord(loc - 2))
      checkInt(ctx, loc, val, 9, rel);
    orInto((v >> 1) & 0xff);
    break;
  case R_C33_DH: {
    uint64_t off = val - dataPointer(loc, rel);
    checkUInt(ctx, loc, off, 26, rel);
    orInto((off >> 13) & 0x1fff);
    break;
  }
  case R_C33_DL: {
    uint64_t off = val - dataPointer(loc, rel);
    if (!isExtWord(loc - 2))
      checkUInt(ctx, loc, off, 13, rel);
    orInto(off & 0x1fff);
    break;
  }
  // A 32-bit offset, modulo 2^32: text and read-only data are below __dp.
  case R_C33_DPH:
    orInto((uint32_t(val - dataPointer(loc, rel)) >> 19) & 0x1fff);
    break;
  case R_C33_DPM: {
    uint32_t off = val - dataPointer(loc, rel);
    if (!isExtWord(loc - 2))
      checkUInt(ctx, loc, off, 19, rel);
    orInto((off >> 6) & 0x1fff);
    break;
  }
  case R_C33_DPL: {
    uint32_t off = val - dataPointer(loc, rel);
    if (!isExtWord(loc - 2))
      checkUInt(ctx, loc, off, 6, rel);
    orInto((off & 0x3f) << 4);
    break;
  }
  case R_C33_DPREL32:
    write32le(loc, val - dataPointer(loc, rel));
    break;
  default:
    Err(ctx) << getErrorLoc(ctx, loc) << "unrecognized relocation " << rel.type;
  }
}

void elf::setC33TargetInfo(Ctx &ctx) { ctx.target.reset(new C33(ctx)); }
