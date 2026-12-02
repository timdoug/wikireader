add_llvm_component_library(LLVMC33Info
  C33TargetInfo.cpp

  LINK_COMPONENTS
  MC
  Support

  ADD_TO_COMPONENT
  C33
  )
