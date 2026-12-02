add_llvm_component_library(LLVMC33Disassembler
  C33Disassembler.cpp

  LINK_COMPONENTS
  C33Desc
  C33Info
  MC
  MCDisassembler
  Support

  ADD_TO_COMPONENT
  C33
  )
