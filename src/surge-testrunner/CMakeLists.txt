# vi:set sw=2 et:
project(surge-testrunner)

surge_add_lib_subdirectory(catch2_v3)

add_executable(${PROJECT_NAME}
  HeadlessNonTestFunctions.cpp
  HeadlessNonTestFunctions.h
  HeadlessPluginLayerProxy.h
  HeadlessUtils.cpp
  HeadlessUtils.h
  Player.cpp
  Player.h
  UnitTestUtilities.cpp
  UnitTestUtilities.h
  UnitTests.cpp
  UnitTestsDSP.cpp
  UnitTestsGOLDEN.cpp
  UnitTestsFLT.cpp
  UnitTestsFX.cpp
  UnitTestsINFRA.cpp
  UnitTestsIO.cpp
  UnitTestsLUA.cpp
  UnitTestsMIDI.cpp
  UnitTestsMOD.cpp
  UnitTestsMSEG.cpp
  UnitTestsNOTEID.cpp
  UnitTestsPARAM.cpp
  UnitTestsQUERY.cpp
  UnitTestsTUN.cpp
  UnitTestsVOICE.cpp
  main.cpp
)

target_link_libraries(${PROJECT_NAME} PRIVATE
  surge-lua-src
  surge::catch2_v3
  surge::surge-common
  juce::juce_audio_basics
)

target_compile_definitions(${PROJECT_NAME} PUBLIC
  JUCE_WEB_BROWSER=0
  JUCE_USE_CURL=0
)

message(STATUS "Using CatchDiscoverTests on ${PROJECT_NAME}" )
catch_discover_tests(${PROJECT_NAME} WORKING_DIRECTORY ${SURGE_SOURCE_DIR})

# run by hand, not in ctest or CI. linux would need the clap posix fd extension in the host
if(SURGE_BUILD_CLAP AND SURGE_BUILD_FX AND (APPLE OR WIN32))
  add_executable(surge-clap-create-race EXCLUDE_FROM_ALL ClapCreateRace.cpp)
  target_link_libraries(surge-clap-create-race PRIVATE clap)
  target_compile_definitions(surge-clap-create-race PRIVATE
    SURGE_FX_CLAP_BINARY="$<TARGET_FILE:surge-fx_CLAP>"
  )
  if(APPLE)
    target_link_libraries(surge-clap-create-race PRIVATE "-framework CoreFoundation")
  endif()
  add_dependencies(surge-clap-create-race surge-fx_CLAP)
endif()
