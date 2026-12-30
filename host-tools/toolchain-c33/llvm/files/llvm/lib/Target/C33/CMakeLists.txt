add_llvm_component_group(C33)

set(LLVM_TARGET_DEFINITIONS C33.td)

tablegen(LLVM C33GenAsmMatcher.inc -gen-asm-matcher)
tablegen(LLVM C33GenAsmWriter.inc -gen-asm-writer)
tablegen(LLVM C33GenCallingConv.inc -gen-callingconv)
tablegen(LLVM C33GenDAGISel.inc -gen-dag-isel)
tablegen(LLVM C33GenDisassemblerTables.inc -gen-disassembler)
tablegen(LLVM C33GenInstrInfo.inc -gen-instr-info)
tablegen(LLVM C33GenMCCodeEmitter.inc -gen-emitter)
tablegen(LLVM C33GenRegisterInfo.inc -gen-register-info)
tablegen(LLVM C33GenSDNodeInfo.inc -gen-sd-node-info)
tablegen(LLVM C33GenSubtargetInfo.inc -gen-subtarget)

add_public_tablegen_target(C33CommonTableGen)

add_llvm_target(C33CodeGen
  C33AsmPrinter.cpp
  C33DelaySlotFiller.cpp
  C33FrameLowering.cpp
  C33InstrInfo.cpp
  C33ISelDAGToDAG.cpp
  C33ISelLowering.cpp
  C33ISelLoweringVector.cpp
  C33RegisterInfo.cpp
  C33SelectionDAGInfo.cpp
  C33SplitNarrowRegs.cpp
  C33Subtarget.cpp
  C33TargetMachine.cpp

  LINK_COMPONENTS
  Analysis
  AsmPrinter
  C33Desc
  C33Info
  CodeGen
  CodeGenTypes
  Core
  MC
  SelectionDAG
  Support
  Target
  TargetParser

  ADD_TO_COMPONENT
  C33
  )

add_subdirectory(AsmParser)
add_subdirectory(Disassembler)
add_subdirectory(MCTargetDesc)
add_subdirectory(TargetInfo)
