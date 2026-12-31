//===-- C33AsmParser.cpp - Parse EPSON gas syntax for the C33 -------------===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The syntax of binutils' tc-c33.c: registers with %, [%rb], [%rb]+ and
// [%sp+imm6] memory operands, relocation operators sym@h/@m/@l, sym@rh/@rm/
// @rl, sym@ah/@al and doff_hi(sym)/doff_lo(sym), and the x pseudos that
// widen an immediate with ext words (xld.w, xadd, xsub, xcmp, xand, xoor,
// xxor, xnot).  sjr/xjr, sjp/xjp and scall/xcall are instructions of their
// own (C33InstrInfo.td).
//
//===----------------------------------------------------------------------===//

#include "MCTargetDesc/C33BaseInfo.h"
#include "MCTargetDesc/C33MCTargetDesc.h"
#include "TargetInfo/C33TargetInfo.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/MC/MCContext.h"
#include "llvm/MC/MCExpr.h"
#include "llvm/MC/MCInst.h"
#include "llvm/MC/MCInstrInfo.h"
#include "llvm/MC/MCParser/AsmLexer.h"
#include "llvm/MC/MCParser/MCParsedAsmOperand.h"
#include "llvm/MC/MCParser/MCTargetAsmParser.h"
#include "llvm/MC/MCStreamer.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/MC/MCValue.h"
#include "llvm/MC/TargetRegistry.h"
#include "llvm/Support/Casting.h"
#include "llvm/Support/Compiler.h"

using namespace llvm;

namespace {

class C33Operand;

class C33AsmParser : public MCTargetAsmParser {
  MCAsmParser &Parser;
  bool InBrackets = false;

  bool matchAndEmitInstruction(SMLoc IDLoc, unsigned &Opcode,
                               OperandVector &Operands, MCStreamer &Out,
                               uint64_t &ErrorInfo,
                               bool MatchingInlineAsm) override;
  bool parseRegister(MCRegister &Reg, SMLoc &StartLoc, SMLoc &EndLoc) override;
  ParseStatus tryParseRegister(MCRegister &Reg, SMLoc &StartLoc,
                               SMLoc &EndLoc) override;
  bool parseInstruction(ParseInstructionInfo &Info, StringRef Name,
                        SMLoc NameLoc, OperandVector &Operands) override;
  bool parsePrimaryExpr(const MCExpr *&Res, SMLoc &EndLoc) override;
  ParseStatus parseDirective(AsmToken DirectiveID) override {
    return ParseStatus::NoMatch;
  }

  unsigned validateTargetOperandClass(MCParsedAsmOperand &Op,
                                      unsigned Kind) override;
  bool parseOperand(OperandVector &Operands);
  bool parseImmExpr(const MCExpr *&E, SMLoc &S, SMLoc &End);
  bool expandXPseudo(StringRef Name, OperandVector &Operands, SMLoc Loc,
                     MCStreamer &Out);
  bool expandXMemory(StringRef Name, OperandVector &Operands, SMLoc Loc,
                     MCStreamer &Out);
  void emit(MCStreamer &Out, SMLoc Loc, unsigned Opcode,
            std::initializer_list<MCOperand> Ops);

#define GET_ASSEMBLER_HEADER
#include "C33GenAsmMatcher.inc"

public:
  enum C33MatchResultTy {
    Match_Dummy = FIRST_TARGET_MATCH_RESULT_TY,
#define GET_OPERAND_DIAGNOSTIC_TYPES
#include "C33GenAsmMatcher.inc"
  };

  C33AsmParser(const MCSubtargetInfo &STI, MCAsmParser &P,
               const MCInstrInfo &MII)
      : MCTargetAsmParser(STI, MII), Parser(P) {
    setAvailableFeatures(ComputeAvailableFeatures(STI.getFeatureBits()));
  }
};

class C33Operand : public MCParsedAsmOperand {
  enum KindTy { k_Tok, k_Reg, k_Imm } Kind;
  StringRef Tok;
  MCRegister Reg;
  const MCExpr *Imm = nullptr;
  SMLoc Start, End;

public:
  C33Operand(KindTy K, SMLoc S, SMLoc E) : Kind(K), Start(S), End(E) {}

  static std::unique_ptr<C33Operand> createToken(StringRef T, SMLoc S) {
    auto Op = std::make_unique<C33Operand>(k_Tok, S, S);
    Op->Tok = T;
    return Op;
  }
  static std::unique_ptr<C33Operand> createReg(MCRegister R, SMLoc S,
                                               SMLoc E) {
    auto Op = std::make_unique<C33Operand>(k_Reg, S, E);
    Op->Reg = R;
    return Op;
  }
  static std::unique_ptr<C33Operand> createImm(const MCExpr *V, SMLoc S,
                                               SMLoc E) {
    auto Op = std::make_unique<C33Operand>(k_Imm, S, E);
    Op->Imm = V;
    return Op;
  }

  bool isToken() const override { return Kind == k_Tok; }
  bool isReg() const override { return Kind == k_Reg; }
  bool isImm() const override { return Kind == k_Imm; }
  bool isMem() const override { return false; }

  StringRef getToken() const {
    assert(isToken());
    return Tok;
  }
  MCRegister getReg() const override {
    assert(isReg());
    return Reg;
  }
  void setReg(MCRegister R) { Reg = R; }
  const MCExpr *getImm() const {
    assert(isImm());
    return Imm;
  }
  SMLoc getStartLoc() const override { return Start; }
  SMLoc getEndLoc() const override { return End; }

  bool getConstant(int64_t &V) const {
    if (!isImm())
      return false;
    return Imm->evaluateAsAbsolute(V);
  }
  bool isConstantIn(int64_t Lo, int64_t Hi) const {
    int64_t V;
    return getConstant(V) && V >= Lo && V <= Hi;
  }

  bool isSImm6() const { return isConstantIn(-32, 31); }
  bool isUImm6() const { return isConstantIn(0, 63); }
  // add or sub %rd,imm6: a constant, or dpoff_l(sym).
  bool isAddImm() const {
    if (auto *S = isImm() ? dyn_cast<MCSpecifierExpr>(Imm) : nullptr)
      return S->getSpecifier() == C33::S_DPOFF_L;
    return isUImm6();
  }
  bool isUImm4() const { return isConstantIn(0, 15); }
  bool isUImm3() const { return isConstantIn(0, 7); }
  bool isUImm2() const { return isConstantIn(0, 3); }
  bool isUImm5() const { return isConstantIn(0, 31); }
  bool isUImm10() const { return isConstantIn(0, 1023); }
  bool isSImm12() const { return isConstantIn(-2048, 2047); }
  bool isSImm13() const { return isConstantIn(-4096, 4095); }
  bool isUImm5Hi() const { return isConstantIn(16, 31); }
  // ext takes the raw 13-bit field, or an expression for a relocation.
  bool isExtImm() const {
    int64_t V;
    if (getConstant(V))
      return V >= -4096 && V <= 8191;
    return isImm();
  }
  // ld.w %rd,sign6: a constant, or a symbol's @l.
  bool isLdImm() const {
    int64_t V;
    if (getConstant(V))
      return V >= -32 && V <= 63;
    return isImm();
  }
  bool isBrTarget() const { return isImm(); }

  void addRegOperands(MCInst &Inst, unsigned N) const {
    Inst.addOperand(MCOperand::createReg(getReg()));
  }
  void addImmOperands(MCInst &Inst, unsigned N) const {
    int64_t V;
    if (getConstant(V))
      Inst.addOperand(MCOperand::createImm(V));
    else
      Inst.addOperand(MCOperand::createExpr(Imm));
  }
  void addExprOperands(MCInst &Inst, unsigned N) const {
    addImmOperands(Inst, N);
  }

  void print(raw_ostream &OS, const MCAsmInfo &MAI) const override {
    switch (Kind) {
    case k_Tok:
      OS << "Token: " << Tok;
      break;
    case k_Reg:
      OS << "Reg: " << Reg.id();
      break;
    case k_Imm:
      OS << "Imm: ";
      MAI.printExpr(OS, *Imm);
      break;
    }
  }
};

} // namespace

#define GET_REGISTER_MATCHER
#define GET_MATCHER_IMPLEMENTATION
#include "C33GenAsmMatcher.inc"

// ll.d and sc.d name a GPR pair by its low register.
unsigned C33AsmParser::validateTargetOperandClass(MCParsedAsmOperand &AsmOp,
                                                  unsigned Kind) {
  static const MCPhysReg Pairs[] = {C33::P0, C33::P2,  C33::P4,  C33::P6,
                                    C33::P8, C33::P10, C33::P12, C33::P14};
  C33Operand &Op = static_cast<C33Operand &>(AsmOp);
  if (Kind != MCK_GPRPair || !Op.isReg() ||
      !getC33MCRegisterClass(C33::GPRRegClassID).contains(Op.getReg()))
    return Match_InvalidOperand;
  unsigned N = getContext().getRegisterInfo()->getEncodingValue(Op.getReg());
  if (N % 2)
    return Match_InvalidOperand;
  Op.setReg(Pairs[N / 2]);
  return Match_Success;
}

bool C33AsmParser::parseRegister(MCRegister &Reg, SMLoc &StartLoc,
                                 SMLoc &EndLoc) {
  if (!tryParseRegister(Reg, StartLoc, EndLoc).isSuccess())
    return Error(StartLoc, "invalid register name");
  return false;
}

ParseStatus C33AsmParser::tryParseRegister(MCRegister &Reg, SMLoc &StartLoc,
                                           SMLoc &EndLoc) {
  AsmLexer &Lexer = getLexer();
  StartLoc = Lexer.getLoc();
  if (Lexer.isNot(AsmToken::Percent))
    return ParseStatus::NoMatch;
  const AsmToken &Next = Lexer.peekTok();
  if (Next.isNot(AsmToken::Identifier))
    return ParseStatus::NoMatch;
  MCRegister R = MatchRegisterName(Next.getIdentifier().lower());
  if (!R || getC33MCRegisterClass(C33::GPRPairRegClassID).contains(R))
    return ParseStatus::NoMatch;
  Parser.Lex(); // %
  EndLoc = Lexer.getTok().getEndLoc();
  Parser.Lex(); // name
  Reg = R;
  return ParseStatus::Success;
}

// The function-call operators, anywhere an expression is parsed: doff_hi(sym)
// and doff_lo(sym) in ext words; funcdesc(sym) and the TLS operators,
// tlsle, tlsie, tlsmod and tlsoff, in data.
bool C33AsmParser::parsePrimaryExpr(const MCExpr *&Res, SMLoc &EndLoc) {
  AsmLexer &Lexer = getLexer();
  if (Lexer.is(AsmToken::Identifier) && Lexer.peekTok().is(AsmToken::LParen)) {
    uint16_t Spec = StringSwitch<uint16_t>(Lexer.getTok().getIdentifier().lower())
                        .Case("doff_hi", C33::S_DOFF_HI)
                        .Case("doff_lo", C33::S_DOFF_LO)
                        .Case("dpoff_h", C33::S_DPOFF_H)
                        .Case("dpoff_m", C33::S_DPOFF_M)
                        .Case("dpoff_l", C33::S_DPOFF_L)
                        .Case("dprel", C33::S_DPREL)
                        .Case("funcdesc", C33::S_FUNCDESC)
                        .Case("tlsle", C33::S_TLSLE)
                        .Case("tlsie", C33::S_TLSIE)
                        .Case("tlsmod", C33::S_TLSMOD)
                        .Case("tlsoff", C33::S_TLSOFF)
                        .Default(C33::S_None);
    if (Spec != C33::S_None) {
      SMLoc S = Lexer.getLoc();
      Parser.Lex(); // name
      Parser.Lex(); // (
      const MCExpr *Sub;
      if (Parser.parseExpression(Sub, EndLoc))
        return true;
      if (Lexer.isNot(AsmToken::RParen))
        return Error(Lexer.getLoc(), "expected ')'");
      EndLoc = Lexer.getTok().getEndLoc();
      Parser.Lex();
      Res = MCSpecifierExpr::create(Sub, Spec, getContext(), S);
      return false;
    }
  }
  return Parser.parsePrimaryExpr(Res, EndLoc, nullptr);
}

// An immediate or symbol, with a relocation operator: sym@h, or doff_hi(sym).
bool C33AsmParser::parseImmExpr(const MCExpr *&E, SMLoc &S, SMLoc &End) {
  AsmLexer &Lexer = getLexer();
  S = Lexer.getLoc();
  MCContext &Ctx = getContext();

  if (Parser.parseExpression(E, End))
    return true;
  if (Lexer.is(AsmToken::At)) {
    Parser.Lex();
    if (Lexer.isNot(AsmToken::Identifier))
      return Error(Lexer.getLoc(), "expected a relocation operator");
    uint16_t Spec = StringSwitch<uint16_t>(Lexer.getTok().getIdentifier().lower())
                        .Case("h", C33::S_H)
                        .Case("m", C33::S_M)
                        .Case("l", C33::S_L)
                        .Case("rh", C33::S_RH)
                        .Case("rm", C33::S_RM)
                        .Case("rl", C33::S_RL)
                        .Case("ah", C33::S_AH)
                        .Case("al", C33::S_AL)
                        .Default(C33::S_None);
    if (Spec == C33::S_None)
      return Error(Lexer.getLoc(), "unknown relocation operator");
    End = Lexer.getTok().getEndLoc();
    Parser.Lex();
    E = MCSpecifierExpr::create(E, Spec, Ctx, S);
  }
  return false;
}

bool C33AsmParser::parseOperand(OperandVector &Operands) {
  AsmLexer &Lexer = getLexer();
  SMLoc S = Lexer.getLoc();

  if (Lexer.is(AsmToken::LBrac)) {
    Operands.push_back(C33Operand::createToken("[", S));
    Parser.Lex();
    InBrackets = true;
    return false;
  }
  if (Lexer.is(AsmToken::RBrac)) {
    // [%sp] is [%sp+0]: the stack pointer has only the displacement form.
    if (Operands.size() >= 2) {
      auto &Last = static_cast<C33Operand &>(*Operands.back());
      auto &Open = static_cast<C33Operand &>(*Operands[Operands.size() - 2]);
      if (Last.isReg() && Last.getReg() == C33::SP && Open.isToken() &&
          Open.getToken() == "[") {
        Operands.push_back(C33Operand::createToken("+", S));
        Operands.push_back(
            C33Operand::createImm(MCConstantExpr::create(0, getContext()), S, S));
      }
    }
    Operands.push_back(C33Operand::createToken("]", S));
    Parser.Lex();
    InBrackets = false;
    // [%rb]+
    if (Lexer.is(AsmToken::Plus)) {
      Operands.push_back(C33Operand::createToken("+", Lexer.getLoc()));
      Parser.Lex();
    }
    return false;
  }
  if (InBrackets && Lexer.is(AsmToken::Plus)) {
    Operands.push_back(C33Operand::createToken("+", S));
    Parser.Lex();
    return false;
  }

  MCRegister Reg;
  SMLoc E;
  if (tryParseRegister(Reg, S, E).isSuccess()) {
    Operands.push_back(C33Operand::createReg(Reg, S, E));
    return false;
  }

  const MCExpr *Expr;
  if (parseImmExpr(Expr, S, E))
    return true;
  Operands.push_back(C33Operand::createImm(Expr, S, E));
  return false;
}

static bool isXPseudo(StringRef Name) {
  return StringSwitch<bool>(Name)
      .Cases({"xld.w", "xadd", "xsub", "xcmp", "xand", "xoor", "xxor",
              "xnot", "xld.b", "xld.ub", "xld.h", "xld.uh"},
             true)
      .Default(false);
}

bool C33AsmParser::parseInstruction(ParseInstructionInfo &Info, StringRef Name,
                                    SMLoc NameLoc, OperandVector &Operands) {
  // gas's shift and rotate pseudos, xsll %rd,imm and the rest: on the PE
  // core every count, 0 to 31, fits the shift itself.
  if (StringSwitch<bool>(Name)
          .Cases({"xsll", "xsrl", "xsra", "xsla", "xrl", "xrr"}, true)
          .Default(false))
    Name = Name.drop_front();
  Operands.push_back(C33Operand::createToken(Name, NameLoc));
  InBrackets = false;
  AsmLexer &Lexer = getLexer();
  while (Lexer.isNot(AsmToken::EndOfStatement)) {
    if (parseOperand(Operands))
      return true;
    // Operands are separated by commas; brackets and + are tokens of their
    // own.
    if (Lexer.is(AsmToken::Comma))
      Parser.Lex();
  }
  Parser.Lex();
  return false;
}

void C33AsmParser::emit(MCStreamer &Out, SMLoc Loc, unsigned Opcode,
                        std::initializer_list<MCOperand> Ops) {
  MCInst I;
  I.setOpcode(Opcode);
  I.setLoc(Loc);
  for (const MCOperand &Op : Ops)
    I.addOperand(Op);
  Out.emitInstruction(I, getSTI());
}

// xld.w %rd,imm32 and the other x pseudos with a register and an immediate:
// one or two ext words for a value beyond the field, then the base
// instruction.  A symbol gets two ext words with @h and @m, and @l in the
// instruction.
// xld.{b,ub,h,uh,w} %rd,[%rb+imm] and [%rb+imm],%rs, and the same with %sp:
// the displacement in ext words.  With %rb they zero-extend 13 or 26 bits;
// with %sp the offset is in bytes, and an aligned offset under 64 units of
// the access size takes the base form.
bool C33AsmParser::expandXMemory(StringRef Name, OperandVector &Operands,
                                 SMLoc Loc, MCStreamer &Out) {
  auto Op = [&](unsigned I) -> C33Operand & {
    return static_cast<C33Operand &>(*Operands[I]);
  };
  auto IsTok = [&](unsigned I, StringRef T) {
    return I < Operands.size() && Op(I).isToken() && Op(I).getToken() == T;
  };
  // Find the bracket group and the data register.
  unsigned Open = IsTok(1, "[") ? 1 : 2;
  bool IsStore = Open == 1;
  if (!IsTok(Open, "[") || Open + 2 >= Operands.size() || !Op(Open + 1).isReg())
    return Error(Loc, "expected a memory operand");
  MCRegister Base = Op(Open + 1).getReg();
  int64_t Disp = 0;
  unsigned Close = Open + 2;
  if (IsTok(Close, "+")) {
    if (Close + 1 >= Operands.size() || !Op(Close + 1).getConstant(Disp))
      return Error(Loc, "expected a constant displacement");
    Close += 2;
  }
  if (!IsTok(Close, "]"))
    return Error(Loc, "expected ']'");
  unsigned DataIdx = IsStore ? Close + 1 : 1;
  if (DataIdx >= Operands.size() || !Op(DataIdx).isReg())
    return Error(Loc, "expected a register");
  MCRegister Data = Op(DataIdx).getReg();
  if (Disp < 0)
    return Error(Loc, "the displacement is unsigned");

  StringRef Width = Name.substr(4); // b, ub, h, uh, w
  unsigned Size = Width.ends_with("w") ? 4 : Width.ends_with("h") ? 2 : 1;
  unsigned RBOpc, SPOpc;
  if (IsStore) {
    if (Width == "ub" || Width == "uh")
      return Error(Loc, "a store lacks an unsigned form");
    RBOpc = Size == 4 ? C33::STW_RB : Size == 2 ? C33::STH_RB : C33::STB_RB;
    SPOpc = Size == 4 ? C33::STW_SP : Size == 2 ? C33::STH_SP : C33::STB_SP;
  } else {
    RBOpc = StringSwitch<unsigned>(Width)
                .Case("b", C33::LDB_RB).Case("ub", C33::LDUB_RB)
                .Case("h", C33::LDH_RB).Case("uh", C33::LDUH_RB)
                .Default(C33::LDW_RB);
    SPOpc = StringSwitch<unsigned>(Width)
                .Case("b", C33::LDB_SP).Case("ub", C33::LDUB_SP)
                .Case("h", C33::LDH_SP).Case("uh", C33::LDUH_SP)
                .Default(C33::LDW_SP);
  }
  uint32_t D = static_cast<uint32_t>(Disp);
  MCOperand DataOp = MCOperand::createReg(Data);
  if (Base == C33::SP) {
    MCOperand SPOp = MCOperand::createReg(C33::SP);
    if (D % Size == 0 && D / Size < 64) {
      emit(Out, Loc, SPOpc, {DataOp, SPOp, MCOperand::createImm(D / Size)});
      return false;
    }
    if (!isUInt<19>(D))
      emit(Out, Loc, C33::EXT, {MCOperand::createImm(C33::immHi13(D))});
    emit(Out, Loc, C33::EXT, {MCOperand::createImm(C33::immMid13(D))});
    emit(Out, Loc, SPOpc, {DataOp, SPOp, MCOperand::createImm(C33::immLo6(D))});
    return false;
  }
  if (!isUInt<26>(D))
    return Error(Loc, "the displacement exceeds 26 bits");
  switch (C33::extWordsForDisp(D)) {
  case 0:
    break;
  case 1:
    emit(Out, Loc, C33::EXT, {MCOperand::createImm(D)});
    break;
  default:
    emit(Out, Loc, C33::EXT, {MCOperand::createImm(D >> 13)});
    emit(Out, Loc, C33::EXT, {MCOperand::createImm(D & 0x1fff)});
    break;
  }
  emit(Out, Loc, RBOpc, {DataOp, MCOperand::createReg(Base)});
  return false;
}

bool C33AsmParser::expandXPseudo(StringRef Name, OperandVector &Operands,
                                 SMLoc Loc, MCStreamer &Out) {
  bool Memory = false;
  for (unsigned I = 1; I < Operands.size(); ++I)
    if (static_cast<C33Operand &>(*Operands[I]).isToken() &&
        static_cast<C33Operand &>(*Operands[I]).getToken() == "[")
      Memory = true;
  if (Memory)
    return expandXMemory(Name, Operands, Loc, Out);
  if (Operands.size() != 3 ||
      !static_cast<C33Operand &>(*Operands[1]).isReg() ||
      !static_cast<C33Operand &>(*Operands[2]).isImm())
    return Error(Loc, "expected a register and an immediate");
  MCRegister Rd = static_cast<C33Operand &>(*Operands[1]).getReg();
  auto &ImmOp = static_cast<C33Operand &>(*Operands[2]);

  unsigned Opc;
  bool Signed = true, Tied = true;
  if (Name == "xld.w") {
    Opc = C33::LDI;
    Tied = false;
  } else if (Name == "xadd") {
    Opc = C33::ADDri;
    Signed = false;
  } else if (Name == "xsub") {
    Opc = C33::SUBri;
    Signed = false;
  } else if (Name == "xcmp") {
    Opc = C33::CMPri;
    Tied = false;
  } else if (Name == "xand") {
    Opc = C33::ANDri;
  } else if (Name == "xoor") {
    Opc = C33::ORri;
  } else if (Name == "xxor") {
    Opc = C33::XORri;
  } else {
    Opc = C33::NOTri;
    Tied = false;
  }

  auto Final = [&](MCOperand Field) {
    if (Tied)
      emit(Out, Loc, Opc, {MCOperand::createReg(Rd), MCOperand::createReg(Rd),
                           Field});
    else
      emit(Out, Loc, Opc, {MCOperand::createReg(Rd), Field});
  };

  int64_t V;
  if (ImmOp.getConstant(V)) {
    uint32_t U = static_cast<uint32_t>(V);
    switch (C33::extWordsForImm6(V, Signed)) {
    case 0:
      Final(MCOperand::createImm(V));
      return false;
    case 1:
      emit(Out, Loc, C33::EXT, {MCOperand::createImm(C33::immMid13(U))});
      Final(MCOperand::createImm(C33::immLo6(U)));
      return false;
    default:
      emit(Out, Loc, C33::EXT, {MCOperand::createImm(C33::immHi13(U))});
      emit(Out, Loc, C33::EXT, {MCOperand::createImm(C33::immMid13(U))});
      Final(MCOperand::createImm(C33::immLo6(U)));
      return false;
    }
  }

  if (Opc != C33::LDI)
    return Error(Loc, "only xld.w takes a symbol");
  MCContext &Ctx = getContext();
  const MCExpr *E = ImmOp.getImm();
  emit(Out, Loc, C33::EXT,
       {MCOperand::createExpr(MCSpecifierExpr::create(E, C33::S_H, Ctx))});
  emit(Out, Loc, C33::EXT,
       {MCOperand::createExpr(MCSpecifierExpr::create(E, C33::S_M, Ctx))});
  Final(MCOperand::createExpr(MCSpecifierExpr::create(E, C33::S_L, Ctx)));
  return false;
}

bool C33AsmParser::matchAndEmitInstruction(SMLoc IDLoc, unsigned &Opcode,
                                           OperandVector &Operands,
                                           MCStreamer &Out,
                                           uint64_t &ErrorInfo,
                                           bool MatchingInlineAsm) {
  StringRef Name = static_cast<C33Operand &>(*Operands[0]).getToken();
  if (isXPseudo(Name))
    return expandXPseudo(Name, Operands, IDLoc, Out);

  MCInst Inst;
  switch (MatchInstructionImpl(Operands, Inst, ErrorInfo, MatchingInlineAsm)) {
  case Match_Success:
    Inst.setLoc(IDLoc);
    Out.emitInstruction(Inst, getSTI());
    return false;
  case Match_MnemonicFail:
    return Error(IDLoc, "invalid instruction mnemonic");
  case Match_MissingFeature:
    return Error(IDLoc, "instruction is unavailable on this core");
  default: {
    SMLoc ErrorLoc = IDLoc;
    if (ErrorInfo != ~0ULL) {
      if (ErrorInfo >= Operands.size())
        return Error(IDLoc, "too few operands for instruction");
      ErrorLoc = Operands[ErrorInfo]->getStartLoc();
      if (ErrorLoc == SMLoc())
        ErrorLoc = IDLoc;
    }
    return Error(ErrorLoc, "invalid operand for instruction");
  }
  }
}

extern "C" LLVM_ABI LLVM_EXTERNAL_VISIBILITY void LLVMInitializeC33AsmParser() {
  RegisterMCAsmParser<C33AsmParser> X(getTheC33Target());
}
