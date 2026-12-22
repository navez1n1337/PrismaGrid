cmake_minimum_required(VERSION 3.22)
project(PrismaGrid VERSION 0.1.0)
set(CMAKE_CXX_STANDARD 17)
include(FetchContent)
FetchContent_Declare(JUCE GIT_REPOSITORY https://github.com/juce-framework/JUCE.git GIT_TAG 8.0.8 GIT_SHALLOW TRUE)
FetchContent_MakeAvailable(JUCE)
juce_add_plugin(PrismaGrid
  COMPANY_NAME "MeuEstudio" PLUGIN_MANUFACTURER_CODE Meus PLUGIN_CODE Prg1
  FORMATS VST3 AU Standalone PRODUCT_NAME "PrismaGrid")
target_sources(PrismaGrid PRIVATE Source/Plugin.cpp)
target_compile_definitions(PrismaGrid PUBLIC JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0)
target_link_libraries(PrismaGrid PRIVATE juce::juce_audio_utils PUBLIC juce::juce_recommended_config_flags)
