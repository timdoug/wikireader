add_llvm_component_library(LLVMC33AsmParser
  C33AsmParser.cpp

  LINK_COMPONENTS
  C33Desc
  C33Info
  MC
  MCParser
  Support
  TargetParser

  ADD_TO_COMPONENT
  C33
  )
