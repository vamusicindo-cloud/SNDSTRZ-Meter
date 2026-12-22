cmake_minimum_required(VERSION 3.22)
project(SNDSTRZMeter VERSION 1.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.8 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(SNDSTRZMeter
  COMPANY_NAME "SNDSTRZ" PLUGIN_MANUFACTURER_CODE Snds PLUGIN_CODE Sdbm
  FORMATS VST3 PRODUCT_NAME "SNDSTRZ Meter" VST3_CATEGORIES Analyzer)
target_sources(SNDSTRZMeter PRIVATE Source/Plugin.cpp)
target_compile_definitions(SNDSTRZMeter PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(SNDSTRZMeter PRIVATE juce::juce_audio_utils juce::juce_dsp
  PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_lto_flags)
