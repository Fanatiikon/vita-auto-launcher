# the toolkit's inet_pton is replaced (see source/online.c)
set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} -Wl,--wrap=inet_pton")

add_executable(VALConfigurator source/main.c source/setup.c source/taiconfig.c source/online.c source/release.c)

target_link_libraries(VALConfigurator
  curl
  ssl
  crypto
  zstd
  vita2d
  SceDisplay_stub
  SceGxm_stub
  ScePgf_stub
  SceCtrl_stub
  SceCommonDialog_stub
  SceSysmodule_stub
  SceAppUtil_stub
  SceAppMgr_stub_weak
  SceIofilemgr_stub
  SceLibKernel_stub
  SceKernelThreadMgr_stub
  SceNet_stub
  SceNetCtl_stub
  ScePower_stub
  z
  pthread
  m
  gcc
)

vita_create_self(eboot.bin VALConfigurator UNSAFE)

vita_create_vpk(VALConfigurator.vpk VALC00001 eboot.bin
  VERSION "01.51"
  NAME "Vita Auto Launcher"
  FILE ${CMAKE_BINARY_DIR}/plugin/VitaAutoLauncher.suprx           plugins/VitaAutoLauncher.suprx
  FILE ${CMAKE_BINARY_DIR}/kernel/ValCover.skprx                   plugins/ValCover.skprx
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/certs/cacert.pem                certs/cacert.pem
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/livearea/contents/template.xml sce_sys/livearea/contents/template.xml
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/livearea/contents/bg0.png     sce_sys/livearea/contents/bg0.png
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/livearea/contents/startup.png sce_sys/livearea/contents/startup.png
  FILE ${CMAKE_CURRENT_SOURCE_DIR}/livearea/icon0.png            sce_sys/icon0.png
)

# the plugins go inside the app, so they have to be built first
add_dependencies(VALConfigurator.vpk-vpk VitaAutoLauncher.suprx-self ValCover.skprx-self)
