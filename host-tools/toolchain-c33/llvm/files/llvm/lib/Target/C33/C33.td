//===-- C33.td - Describe the C33 target machine -----------*- tablegen -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// The Seiko Epson S1C33 family: a 32-bit core with 16-bit instructions, ext
// prefixes for wider immediates and one delay slot on branches.  Code is
// generated for the PE core (S1C33E07), the WikiReader's.
//
//===----------------------------------------------------------------------===//

include "llvm/Target/Target.td"

//===----------------------------------------------------------------------===//
// Subtarget features
//===----------------------------------------------------------------------===//

def FeaturePE : SubtargetFeature<"pe", "IsPE", "true", "The C33 PE core">;
// A call or jump to another section or file: two ext words, which reach
// anywhere, or with -long-calls one, which reaches 4 MB (GCC's
// -mno-long-calls).
def FeatureLongCalls : SubtargetFeature<"long-calls", "UseLongCalls", "true",
                                        "Call through two ext prefixes">;

//===----------------------------------------------------------------------===//
// Register file, calling convention, instructions
//===----------------------------------------------------------------------===//

include "C33RegisterInfo.td"
include "C33CallingConv.td"
include "C33InstrInfo.td"

def C33InstrInfo : InstrInfo;

defm : RemapAllTargetPseudoPointerOperands<GPR>;

//===----------------------------------------------------------------------===//
// Processors
//===----------------------------------------------------------------------===//

def : ProcessorModel<"generic", NoSchedModel, [FeaturePE, FeatureLongCalls]>;
def : ProcessorModel<"c33pe", NoSchedModel, [FeaturePE, FeatureLongCalls]>;

//===----------------------------------------------------------------------===//
// Assembly
//===----------------------------------------------------------------------===//

def C33AsmParser : AsmParser {
  let ShouldEmitMatchRegisterAltName = 0;
}

def C33AsmParserVariant : AsmParserVariant {
  let RegisterPrefix = "%";
}

def C33InstPrinter : AsmWriter {
  string AsmWriterClassName = "InstPrinter";
  bit isMCAsmWriter = 1;
}

def C33 : Target {
  let InstructionSet = C33InstrInfo;
  let AssemblyParsers = [C33AsmParser];
  let AssemblyParserVariants = [C33AsmParserVariant];
  let AssemblyWriters = [C33InstPrinter];
  let AllowRegisterRenaming = 1;
}
