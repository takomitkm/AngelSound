add_executable(test_wav test_wav.c)
target_link_libraries(test_wav PRIVATE angelsound_common)
add_test(NAME wav COMMAND test_wav)

add_executable(test_practice test_practice.c)
target_link_libraries(test_practice PRIVATE angelsound_common)
add_test(NAME practice COMMAND test_practice)

add_executable(test_recordlist test_recordlist.c)
target_link_libraries(test_recordlist PRIVATE angelsound_common)
add_test(NAME recordlist COMMAND test_recordlist)

add_executable(test_storage_pure test_storage_pure.c)
target_link_libraries(test_storage_pure PRIVATE angelsound_common)
add_test(NAME storage_pure COMMAND test_storage_pure)

add_executable(test_ui_layout test_ui_layout.c)
target_link_libraries(test_ui_layout PRIVATE angelsound_common)
add_test(NAME ui_layout COMMAND test_ui_layout)

if(NOT ANGELSOUND_PURE_ONLY)
add_executable(test_audio_format test_audio_format.c)
target_link_libraries(test_audio_format PRIVATE angelsound_audio)
add_test(NAME audio_format COMMAND test_audio_format)

# A1: engine state machine / ownership contract on the SDL dummy audio driver.
add_executable(test_audio_engine test_audio_engine.c)
target_link_libraries(test_audio_engine PRIVATE angelsound_audio)
add_test(NAME audio_engine COMMAND test_audio_engine)
# Guard against a hang on a runner without a usable audio backend: fail fast
# instead of blocking the whole CI job until its 30-minute cap.
set_tests_properties(audio_engine PROPERTIES TIMEOUT 60)
endif() # NOT ANGELSOUND_PURE_ONLY
# A2: the publish path must not overwrite an existing file.  Runs the real
# platform primitive (MoveFileExW without REPLACE_EXISTING on Windows,
# link+unlink / exclusive-probe+rename elsewhere) with no SDL device, so it is
# exercised on every platform including the headless Windows runner.
add_executable(test_storage_publish test_storage_publish.c)
target_link_libraries(test_storage_publish PRIVATE angelsound_common)
add_test(NAME storage_publish COMMAND test_storage_publish)
set_tests_properties(storage_publish PROPERTIES TIMEOUT 60)

# A2 concurrency: several threads publish the same suggested name at once and
# must each get a distinct file with an intact payload (the real race the
# single-threaded publish test cannot express).  Native threads: MinGW has no
# <threads.h>.
find_package(Threads REQUIRED)
add_executable(test_storage_concurrent test_storage_concurrent.c)
target_link_libraries(test_storage_concurrent PRIVATE angelsound_common Threads::Threads)
add_test(NAME storage_concurrent COMMAND test_storage_concurrent)
set_tests_properties(storage_concurrent PROPERTIES TIMEOUT 60)

# A2 cross-process: six separate PROCESSES publish the same suggested name
# at once.  Only a real second instance can express a no-clobber guarantee
# that depends on separate kernel state.
add_executable(test_storage_xproc test_storage_xproc.c)
target_link_libraries(test_storage_xproc PRIVATE angelsound_common)
add_test(NAME storage_xproc COMMAND test_storage_xproc)
set_tests_properties(storage_xproc PROPERTIES TIMEOUT 120)
