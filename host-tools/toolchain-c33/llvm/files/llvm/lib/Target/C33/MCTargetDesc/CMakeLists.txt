add_llvm_component_library(LLVMC33Desc
  C33AsmBackend.cpp
  C33ELFObjectWriter.cpp
  C33InstPrinter.cpp
  C33MCAsmInfo.cpp
  C33MCCodeEmitter.cpp
  C33MCTargetDesc.cpp

  LINK_COMPONENTS
  C33Info
  MC
  MCDisassembler
  Support
  TargetParser

  ADD_TO_COMPONENT
  C33
  )
