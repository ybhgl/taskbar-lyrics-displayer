cmake_minimum_required(VERSION 3.25)

# CMake Presets 会在首次 configure 时提供 vcpkg toolchain。对于未选择
# preset 的 IDE profile（例如 CLion 直接执行 cmake -S/-B），也在第一个
# project() 之前从 VCPKG_ROOT 加载同一 toolchain。vcpkg manifest mode 会
# 随后读取 vcpkg.json，并在 configure 阶段自动安装/更新依赖。
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE AND
   DEFINED ENV{VCPKG_ROOT} AND
   NOT "$ENV{VCPKG_ROOT}" STREQUAL "")
    set(_vcpkg_toolchain "$ENV{VCPKG_ROOT}/scripts/buildsystems/vcpkg.cmake")
    cmake_path(NORMAL_PATH _vcpkg_toolchain)

    if(NOT EXISTS "${_vcpkg_toolchain}")
        message(FATAL_ERROR
            "VCPKG_ROOT is set to '$ENV{VCPKG_ROOT}', but the vcpkg CMake "
            "toolchain does not exist at '${_vcpkg_toolchain}'.")
    endif()

    set(CMAKE_TOOLCHAIN_FILE "${_vcpkg_toolchain}" CACHE FILEPATH
        "vcpkg toolchain loaded before project()")
    unset(_vcpkg_toolchain)
endif()

if(DEFINED CMAKE_TOOLCHAIN_FILE)
    set(VCPKG_TARGET_TRIPLET "x64-windows" CACHE STRING
        "vcpkg target triplet")
    set(VCPKG_MANIFEST_DIR "${CMAKE_CURRENT_SOURCE_DIR}" CACHE PATH
        "Directory containing vcpkg.json")
    set(VCPKG_INSTALLED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed" CACHE PATH
        "Shared vcpkg manifest installation directory")
endif()

project(WindowsTaskbarLyrics LANGUAGES CXX)

include(CTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(CURL REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
# OpenCC 导出的链接接口引用 rapidjson 目标，但其配置文件未声明该依赖，需要先引入。
find_package(RapidJSON CONFIG REQUIRED)
find_package(OpenCC CONFIG REQUIRED)
find_package(TagLib CONFIG REQUIRED)
find_package(yaml-cpp CONFIG REQUIRED)
find_package(ZLIB REQUIRED)

# 从 app_info.h 同步版本号给资源脚本（VS_VERSION_INFO），避免多处维护漂移。
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/app_info.h")
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/src/app_info.h" _app_info_content)
if(_app_info_content MATCHES "kVersion\\[\\][ \t]*=[ \t]*L\"([0-9]+)\\.([0-9]+)\\.([0-9]+)\"")
    set(APP_VERSION_MAJOR "${CMAKE_MATCH_1}")
    set(APP_VERSION_MINOR "${CMAKE_MATCH_2}")
    set(APP_VERSION_PATCH "${CMAKE_MATCH_3}")
    set(APP_VERSION_STRING "${APP_VERSION_MAJOR}.${APP_VERSION_MINOR}.${APP_VERSION_PATCH}")
else()
    set(APP_VERSION_MAJOR "0")
    set(APP_VERSION_MINOR "0")
    set(APP_VERSION_PATCH "0")
    set(APP_VERSION_STRING "0.0.0")
endif()

# 生成资源脚本（嵌入深浅主题 ICO 图标与版本信息）
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/resource.rc.in
               ${CMAKE_CURRENT_BINARY_DIR}/resource.rc @ONLY)

# RC 里通过 1 24 "..." 引用的外部文件不会被 Ninja 自动跟踪，
# 显式声明依赖，否则改清单/图标后资源不会重编（曾导致 Debug 静默使用过期清单）
set_source_files_properties(${CMAKE_CURRENT_BINARY_DIR}/resource.rc
    PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/app.manifest;${CMAKE_CURRENT_SOURCE_DIR}/asset/logo-dark.ico;${CMAKE_CURRENT_SOURCE_DIR}/asset/logo-light.ico;${CMAKE_CURRENT_SOURCE_DIR}/asset/dock_pet_sprites.png")

set(WINDOWS_TASKBAR_LYRICS_CORE_SOURCES
    src/app/presentation_model.cpp
    src/diagnostics/crash_dump.cpp
    src/diagnostics/diagnostic_bundle.cpp
    src/diagnostics/redaction.cpp
    src/diagnostics/self_healing.cpp
    src/diagnostics/zip_writer.cpp
    src/graphics/color_contrast.cpp
    src/graphics/gdiplus_runtime.cpp
    src/graphics/pixel_luminance.cpp
    src/idle/holiday_festival.cpp
    src/logging/runtime_logger.cpp
    src/lyric/ai_chat_client.cpp
    src/lyric/ai_easter_eggs.cpp
    src/lyric/ai_pet_choreography.cpp
    src/lyric/ai_pet_remarks.cpp
    src/lyric/ai_request_scheduler.cpp
    src/lyric/ai_secondary_lyric.cpp
    src/lyric/ai_song_analysis.cpp
    src/lyric/ai_syllable_timing.cpp
    src/lyric/ai_track_match.cpp
    src/lyric/chinese_simplify.cpp
    src/lyric/cover_provider.cpp
    src/lyric/custom_local_lyric_index.cpp
    src/lyric/local_lyric_index.cpp
    src/lyric/lrc_parser.cpp
    src/lyric/lyric_http.cpp
    src/lyric/lyric_matching.cpp
    src/lyric/lyric_provider.cpp
    src/lyric/lyricsfile_parser.cpp
    src/lyric/qrc_decoder.cpp
    src/lyric/qrc_des.cpp
    src/lyric/simulated_karaoke.cpp
    src/lyric/word_timing.cpp
    src/lyric/sources/kugou_lyric_source.cpp
    src/lyric/sources/lrclib_lyric_source.cpp
    src/lyric/sources/netease_lyric_source.cpp
    src/lyric/sources/qq_lyric_source.cpp
    src/lyric/sources/soda_lyric_source.cpp
    src/media/playback_controller.cpp
    src/media/player_source.cpp
    src/media/smtc_ipc.cpp
    src/media/track_identity.cpp
    src/settings/app_settings.cpp
    src/settings/display_rules.cpp
    src/settings/settings_store.cpp
    src/settings/taskbar_appearance.cpp
    src/ui/fluent_theme.cpp
    src/ui/card_material.cpp
    src/ui/card_timing.cpp
    src/ui/mica_texture.cpp
    src/ui/markdown_document.cpp
    src/ui/media_popup/page_layout.cpp
    src/ui/text_edit_buffer.cpp
    src/monitor/battery/device_table.cpp
    src/monitor/battery/hid_catalog.cpp
    src/monitor/battery/table_data_a.cpp
    src/monitor/battery/table_data_b.cpp
    src/monitor/battery/table_data_c.cpp
    src/monitor/battery/razer_devices.cpp
    src/monitor/battery/lightspeed.cpp
    src/monitor/battery/charging_trend.cpp
    src/monitor/battery/driver.cpp
    src/monitor/battery/driver_util.cpp
    src/monitor/battery/hid_io.cpp
    src/monitor/battery/table_driver.cpp
    src/monitor/battery/drivers/akko.cpp
    src/monitor/battery/drivers/atk_holtek.cpp
    src/monitor/battery/drivers/atk_serial.cpp
    src/monitor/battery/drivers/audeze.cpp
    src/monitor/battery/drivers/barracuda_x.cpp
    src/monitor/battery/drivers/beken.cpp
    src/monitor/battery/drivers/bitmouse.cpp
    src/monitor/battery/drivers/bloody.cpp
    src/monitor/battery/drivers/bytech.cpp
    src/monitor/battery/drivers/bytech_8k.cpp
    src/monitor/battery/drivers/cherry.cpp
    src/monitor/battery/drivers/compx.cpp
    src/monitor/battery/drivers/controllers.cpp
    src/monitor/battery/drivers/corsair_nxp.cpp
    src/monitor/battery/drivers/darmoshark.cpp
    src/monitor/battery/drivers/elecom.cpp
    src/monitor/battery/drivers/gearhub.cpp
    src/monitor/battery/drivers/glorious_v2.cpp
    src/monitor/battery/drivers/hidpp.cpp
    src/monitor/battery/drivers/hs6209.cpp
    src/monitor/battery/drivers/inzone.cpp
    src/monitor/battery/drivers/inzone_serial.cpp
    src/monitor/battery/drivers/kraken_serial.cpp
    src/monitor/battery/drivers/kysona.cpp
    src/monitor/battery/drivers/logitech_f2.cpp
    src/monitor/battery/drivers/mchose.cpp
    src/monitor/battery/drivers/mchose_mouse.cpp
    src/monitor/battery/drivers/msi_gm41.cpp
    src/monitor/battery/drivers/nintendo.cpp
    src/monitor/battery/drivers/playstation.cpp
    src/monitor/battery/drivers/pulse3d.cpp
    src/monitor/battery/drivers/rapoo.cpp
    src/monitor/battery/drivers/rawm.cpp
    src/monitor/battery/drivers/razer.cpp
    src/monitor/battery/drivers/rog_omni.cpp
    src/monitor/battery/drivers/sinowealth.cpp
    src/monitor/battery/drivers/turtle_beach.cpp
    src/monitor/battery/drivers/yjx.cpp
    src/monitor/battery/drivers/zowie.cpp
    src/ui/settings/ai_section.cpp
    src/ui/settings/lyric_section.cpp
    src/ui/settings/search_model.cpp
    src/ui/settings/sections_commands.cpp
    src/ui/settings/sections_create.cpp
    src/ui/settings/sections_disabled.cpp
    src/ui/settings/sections_state.cpp
    src/ui/settings/spectrum_section.cpp
    src/ui/taskbar/color_transition.cpp
    src/ui/taskbar/floating_controller.cpp
    src/ui/taskbar/interaction.cpp
    src/ui/taskbar/interlude_indicator.cpp
    src/ui/taskbar/karaoke_timeline.cpp
    src/ui/taskbar/karaoke_tracker.cpp
    src/ui/taskbar/layout.cpp
    src/ui/taskbar/lyric_panel_layout.cpp
    src/ui/taskbar/paused_content.cpp
    src/ui/taskbar/pet_choreography.cpp
    src/ui/taskbar/pet_remarks.cpp
    src/ui/taskbar/placement.cpp
    src/ui/taskbar/scene_transition.cpp
    src/ui/taskbar/text_scroll.cpp
    src/ui/taskbar/vinyl_animation.cpp
    src/ui/taskbar/word_wave_renderer.cpp
    src/update/update_service.cpp
    src/util/background_threads.cpp
    src/util/base64.cpp
    src/util/cache_cleanup.cpp
    src/util/credential_store.cpp
    src/util/dominant_color.cpp
    src/util/process_elevation.cpp
    src/util/text_encoding.cpp
)

add_library(WindowsTaskbarLyricsCore OBJECT ${WINDOWS_TASKBAR_LYRICS_CORE_SOURCES})
target_include_directories(WindowsTaskbarLyricsCore PUBLIC src third_party)
target_compile_definitions(WindowsTaskbarLyricsCore PUBLIC
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(WindowsTaskbarLyricsCore PUBLIC /utf-8 /EHsc
    $<$<CONFIG:Release>:/Zi /FS>)
target_link_libraries(WindowsTaskbarLyricsCore PUBLIC
    CURL::libcurl
    nlohmann_json::nlohmann_json
    OpenCC::OpenCC
    TagLib::tag
    yaml-cpp::yaml-cpp
    ZLIB::ZLIB
    windowsapp
    winhttp
    d2d1
    dwrite
    dwmapi
    gdiplus
    user32
    gdi32
    shell32
    ole32
    oleaut32
    advapi32
    taskschd
    pdh
    psapi
    setupapi
    hid
)

add_executable(WindowsTaskbarLyrics
    src/main.cpp
    src/ui/taskbar/resource_icons.cpp
    src/ui/taskbar/resource_panel.cpp
    src/ui/resource_hover_panel.cpp
    src/ui/resource_detail_popup.cpp
    src/ui/taskbar/cover_image.cpp
    src/ui/taskbar/floating_renderer.cpp
    src/ui/taskbar/lyric_panel_renderer.cpp
    src/ui/taskbar/song_overlay_transition.cpp
    src/ui/taskbar/lyric_text_renderer.cpp
    src/ui/ui_dispatcher.cpp
    src/ui/settings/search_palette.cpp
    src/ui/settings/slider_editor.cpp
    src/ui/settings/row_painters.cpp
    src/ui/settings/page_visuals.cpp
    src/ui/media_popup/backdrop_controller.cpp
    src/ui/card_background.cpp
    src/ui/media_popup/page_painter_common.cpp
    src/ui/media_popup/media_page_painter.cpp
    src/ui/media_popup/idle_page_painter.cpp
    src/ui/media_popup/volume_panel.cpp
    src/ui/media_popup/lyric_panel.cpp
    src/ui/taskbar/idle_background_renderer.cpp
    src/ui/taskbar/spectrum_renderer.cpp
    src/ui/taskbar/vinyl_renderer.cpp
    src/ui/taskbar/cover_effects.cpp
    src/ui/taskbar/placement_probe.cpp
    src/ui/taskbar/appbar_registration.cpp
    src/ui/taskbar/lyric_effects_renderer.cpp
    src/ui/taskbar/lyric_easter_eggs.cpp
    src/ui/taskbar/lyric_easter_egg_scenes.cpp
    src/ui/taskbar/lyric_easter_egg_nature.cpp
    src/ui/taskbar/lyric_city_landmarks.cpp
    src/ui/taskbar/lyric_typesetter.cpp
    src/ui/taskbar/ai_marker_inline.cpp
    src/app/application_dialogs.cpp
    src/app/application_diagnostics.cpp
    src/app/application_cache_cleanup.cpp
    src/app/application_lifecycle.cpp
    src/app/application_plugins.cpp
    src/app/application_presentation.cpp
    src/app/application_settings.cpp
    src/app/application_support.cpp
    src/app/application_taskbar.cpp
    src/app/application_tray.cpp
    src/idle/idle_controller.cpp
    src/ui/settings/artwork.cpp
    src/ui/taskbar/platform.cpp
    src/ui/taskbar/text_effects_cache.cpp
    src/ui/taskbar/window_attachment.cpp
    src/media/smtc_monitor.cpp
    src/media/smtc_host.cpp
    src/media/smtc_host_process.cpp
    src/media/kugou_timeline_runner.cpp
    src/media/smtc/smtc_common.cpp
    src/media/smtc/qq_music_smtc_adapter.cpp
    src/media/smtc/netease_smtc_adapter.cpp
    src/media/smtc/sampled_smtc_adapter.cpp
    src/media/smtc/kugou_smtc_adapter.cpp
    src/media/audio_spectrum.cpp
    src/media/app_volume.cpp
    src/monitor/resource_monitor.cpp
    src/monitor/cpu_memory_sampler.cpp
    src/monitor/gpu_sampler.cpp
    src/monitor/gpu_sensors.cpp
    src/monitor/network_sampler.cpp
    src/monitor/disk_sampler.cpp
    src/monitor/battery_sampler.cpp
    src/monitor/battery_status_monitor.cpp
    src/monitor/battery/battery_engine.cpp
    src/monitor/battery/system_batteries.cpp
    src/monitor/battery/ble_batteries.cpp
    src/monitor/process_sampler.cpp
    src/monitor/process_gpu_sampler.cpp
    src/monitor/process_net_sampler.cpp
    src/monitor/net_info_sampler.cpp
    src/monitor/ui_hang_watchdog.cpp
    src/idle/idle_quote_provider.cpp
    src/idle/ticktick_provider.cpp
    src/graphics/bitmap_renderer.cpp
    src/graphics/composition_renderer.cpp
    src/graphics/album_glow.cpp
    src/ui/media_control_icons.cpp
    src/ui/dock_pet.cpp
    src/ui/settings_icons.cpp
    src/ui/media_popup.cpp
    src/ui/anchored_popup.cpp
    src/ui/progress_popup.cpp
    src/ui/pet_bubble.cpp
    src/ui/volume_popup.cpp
    src/ui/app_volume_list.cpp
    src/ui/dock_backdrop.cpp
    src/ui/song_toast.cpp
    src/ui/battery_alert_dialog.cpp
    src/ui/battery_poll_dialog.cpp
    src/ui/battery_alert_toast.cpp
    src/ui/app_icon.cpp
    src/ui/platform_icon.cpp
    src/ui/fluent_dialog_surface.cpp
    src/ui/message_dialog.cpp
    src/ui/onboarding_dialog.cpp
    src/ui/taskbar_host.cpp
    src/ui/about_dialog.cpp
    src/ui/release_notes_view.cpp
    src/ui/manual_search_dialog.cpp
    src/ui/manual_search_preview.cpp
    src/ui/fluent_controls.cpp
    src/ui/fluent_chrome.cpp
    src/ui/fluent_menu.cpp
    src/ui/font_picker_dialog.cpp
    src/ui/color_picker_dialog.cpp
    src/ui/idle_app_name_dialog.cpp
    src/ui/font_color_dialog.cpp
    src/ui/settings_dialog.cpp
    src/ui/runtime_log_dialog.cpp
    src/update/startup_update_check.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/resource.rc
)

# 清单文件已通过 resource.rc 嵌入（app.manifest），关闭链接器的默认清单生成，避免重复。
# Release 使用 Windows 子系统（不弹控制台黑窗），代码入口是 main()，
# 需显式指定 CRT 入口 mainCRTStartup；Debug 保留控制台便于查看日志。
# Release 同时生成独立 PDB 符号文件（仅用于 CI 归档排查线上 MiniDump，不打进安装包），
# 并显式保留 /OPT:REF /OPT:ICF 优化，避免 /DEBUG 关闭死代码消除。
target_link_options(WindowsTaskbarLyrics PRIVATE /MANIFEST:NO
    $<$<CONFIG:Release>:/SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup /DEBUG:FULL /OPT:REF /OPT:ICF>)

target_compile_definitions(WindowsTaskbarLyrics PRIVATE
    $<$<CONFIG:Release>:QQMUSICLYRIC_RELEASE_BUILD=1>)

# 繁体转简体显示使用 OpenCC t2s 配置与词典，构建目录和发布目录都放在主程序旁的 opencc 子目录。
set(_opencc_share_dir "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/opencc")
set(OPENCC_T2S_DATA_FILES
    "${_opencc_share_dir}/t2s.json"
    "${_opencc_share_dir}/TSPhrases.ocd2"
    "${_opencc_share_dir}/TSCharacters.ocd2")
unset(_opencc_share_dir)
add_custom_command(TARGET WindowsTaskbarLyrics POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:WindowsTaskbarLyrics>/opencc"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different ${OPENCC_T2S_DATA_FILES}
            "$<TARGET_FILE_DIR:WindowsTaskbarLyrics>/opencc"
    VERBATIM)

target_link_libraries(WindowsTaskbarLyrics PRIVATE
    WindowsTaskbarLyricsCore
    d3d11
    dxgi
    dxguid
    dcomp
    coremessaging
    shcore
    uiautomationcore
    uxtheme
    comctl32
    windowscodecs
    iphlpapi
    ws2_32
    powrprof
    setupapi
    hid
    cfgmgr32
    winmm
    wtsapi32
    version
)

# 酷狗音乐进度插件：独立可执行文件，只读访问酷狗进程内存；只依赖协议头文件，不链接主程序代码。
# 随安装包放在主程序目录的 plugins 子目录，用户在设置中点击安装后复制到配置目录才会运行。
# 构建目录中同样输出到主程序旁的 plugins 子目录，直接运行构建产物即可安装。
add_executable(KugouTimelinePlugin WIN32
    src/plugins/kugou/kugou_timeline_main.cpp
    src/plugins/kugou/kugou_timeline.rc
)
get_property(_kugou_plugin_multi_config GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(_kugou_plugin_multi_config)
    set(_kugou_plugin_output_dir "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/plugins")
else()
    set(_kugou_plugin_output_dir "${CMAKE_CURRENT_BINARY_DIR}/plugins")
endif()
set_target_properties(KugouTimelinePlugin PROPERTIES
    OUTPUT_NAME kugou-timeline
    RUNTIME_OUTPUT_DIRECTORY "${_kugou_plugin_output_dir}")
unset(_kugou_plugin_output_dir)
unset(_kugou_plugin_multi_config)
# 只构建主程序时也同步产出附带的插件，避免程序目录缺少插件导致设置页无法安装。
add_dependencies(WindowsTaskbarLyrics KugouTimelinePlugin)
target_include_directories(KugouTimelinePlugin PRIVATE src)
target_compile_definitions(KugouTimelinePlugin PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(KugouTimelinePlugin PRIVATE /utf-8 /EHsc
    $<$<CONFIG:Release>:/Zi /FS>)
target_link_options(KugouTimelinePlugin PRIVATE
    $<$<CONFIG:Release>:/DEBUG:FULL /OPT:REF /OPT:ICF>)

if(BUILD_TESTING)
    add_executable(WindowsTaskbarLyricsParserTests
        tests/test_main.cpp
        tests/cache_cleanup_tests.cpp
        tests/diagnostics_tests.cpp
        tests/lrc_parser_tests.cpp
        tests/lyric_sources_and_local_tests.cpp
        tests/settings_logic_tests.cpp
        tests/resource_monitor_tests.cpp
        tests/battery_hid_tests.cpp
        tests/smtc_ipc_tests.cpp
        tests/transition_and_state_tests.cpp
        tests/layout_and_sections_tests.cpp
        tests/playback_and_presentation_tests.cpp
        tests/soda_logic_tests.cpp
        tests/ui_text_and_controls_tests.cpp
        tests/update_and_markdown_tests.cpp
    )
    target_link_libraries(WindowsTaskbarLyricsParserTests PRIVATE
        WindowsTaskbarLyricsCore
    )
    add_test(NAME WindowsTaskbarLyricsParserTests COMMAND WindowsTaskbarLyricsParserTests)
endif()

# CMake owns the deployable application layout. Packaging tools consume this
# staging tree instead of reaching into a generator-specific build directory.
install(TARGETS WindowsTaskbarLyrics
    RUNTIME_DEPENDENCIES
        PRE_EXCLUDE_REGEXES
            "api-ms-.*"
            "ext-ms-.*"
        POST_EXCLUDE_REGEXES
            ".*[\\\\/][Ss]ystem32[\\\\/].*"
    RUNTIME DESTINATION .)
install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" DESTINATION .)
install(TARGETS KugouTimelinePlugin RUNTIME DESTINATION plugins)
install(FILES ${OPENCC_T2S_DATA_FILES} DESTINATION opencc)
if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/yaml-cpp/copyright"
            DESTINATION . RENAME LICENSE-yaml-cpp OPTIONAL)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/opencc/copyright"
            DESTINATION . RENAME LICENSE-opencc OPTIONAL)
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/marisa-trie/copyright"
            DESTINATION . RENAME LICENSE-marisa-trie OPTIONAL)
endif()
