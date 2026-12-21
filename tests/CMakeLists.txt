set(PICASA4EVA_CORE_SOURCES ${PICASA4EVA_SOURCES})
list(REMOVE_ITEM PICASA4EVA_CORE_SOURCES src/main.cpp)
if(WIN32)
    # Keep in sync with the Windows-only target_sources() of the app target.
    list(APPEND PICASA4EVA_CORE_SOURCES
        src/scanner/WinRecursiveWatcher.h
        src/scanner/WinRecursiveWatcher.cpp
    )
endif()
list(TRANSFORM PICASA4EVA_CORE_SOURCES PREPEND "${PROJECT_SOURCE_DIR}/")

add_library(picasa4eva_core STATIC ${PICASA4EVA_CORE_SOURCES})

target_include_directories(picasa4eva_core PUBLIC ${PROJECT_SOURCE_DIR}/src)

# Keep in sync with the link libraries of the app target.
target_link_libraries(picasa4eva_core PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::Sql
    Qt6::Concurrent
    Qt6::Multimedia
    Qt6::Network
)

if(WIN32)
    target_link_libraries(picasa4eva_core PUBLIC
        shell32
        ole32
        oleaut32
        gdi32
        windowscodecs
        portabledeviceguids
        windowsapp
    )
endif()

file(GLOB PICASA4EVA_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tst_*.cpp")
foreach(test_source ${PICASA4EVA_TEST_SOURCES})
    get_filename_component(test_name "${test_source}" NAME_WE)
    add_executable(${test_name} "${test_source}")
    target_link_libraries(${test_name} PRIVATE picasa4eva_core Qt6::Test)
    add_test(NAME ${test_name} COMMAND ${test_name})
    set_tests_properties(${test_name} PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
        TIMEOUT 120
    )
endforeach()
