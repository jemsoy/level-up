cmake_minimum_required(VERSION 3.22)
set(CMAKE_OSX_DEPLOYMENT_TARGET "11.0" CACHE STRING "")
project(LevelUp VERSION 1.0.0 LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 17)

set(JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/JUCE" CACHE PATH "Path to JUCE")
add_subdirectory("${JUCE_DIR}" juce)

juce_add_plugin(LevelUp
    PRODUCT_NAME "Level Up"
    COMPANY_NAME "Jemsii"
    PLUGIN_MANUFACTURER_CODE Jmsi
    PLUGIN_CODE Lvup
    FORMATS VST3
    VST3_CATEGORIES Fx Dynamics
    COPY_PLUGIN_AFTER_BUILD ${COPY_AFTER_BUILD})

juce_add_binary_data(LevelUpArt SOURCES assets/background.jpg assets/title.png assets/grain.png)
target_sources(LevelUp PRIVATE Source/Plugin.cpp)
target_compile_definitions(LevelUp PUBLIC
    JUCE_WEB_BROWSER=0 JUCE_USE_CURL=0 JUCE_VST3_CAN_REPLACE_VST2=0 JUCE_DISPLAY_SPLASH_SCREEN=0
    JUCE_USE_XRANDR=0 JUCE_USE_XINERAMA=0 JUCE_USE_XCURSOR=0 JUCE_USE_XSHM=0 JUCE_USE_XRENDER=0 JUCE_USE_XINPUT=0)
target_link_libraries(LevelUp
    PRIVATE LevelUpArt juce::juce_audio_processors
    PUBLIC juce::juce_recommended_config_flags juce::juce_recommended_warning_flags)
