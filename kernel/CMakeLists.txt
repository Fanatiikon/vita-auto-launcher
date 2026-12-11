add_executable(ValCover main.c)

target_link_libraries(ValCover
  taihenForKernel_stub
  SceDisplayForDriver_stub
  SceSysmemForDriver_stub
  SceThreadmgrForDriver_stub
  SceProcessmgrForDriver_stub
  SceSysclibForDriver_stub
  SceProcEventForDriver_stub
  SceCtrlForDriver_stub
  SceIofilemgrForDriver_stub
)

set_target_properties(ValCover
  PROPERTIES LINK_FLAGS "-nostdlib"
)

vita_create_self(ValCover.skprx ValCover
  CONFIG ${CMAKE_CURRENT_SOURCE_DIR}/exports.yml
  UNSAFE
)

# the library the user plugin links against to call us
vita_create_stubs(stubs ValCover ${CMAKE_CURRENT_SOURCE_DIR}/exports.yml KERNEL)
