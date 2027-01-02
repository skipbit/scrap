# --- Google Test integration ---
find_package(GoogleTest REQUIRED)
include(GoogleTest)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/test)

# Helpers shared by the tests of more than one module
add_library(scrap_test_support STATIC
    support/Crc32.cpp
    support/FakeOciRegistry.cpp
    support/Fifo.cpp
    support/GitTestRepository.cpp
    support/HeldPipe.cpp
    support/HttpTestServer.cpp
    support/RecordingScript.cpp
    support/ScopedVariable.cpp
    support/StoredGz.cpp
    support/StoredXz.cpp
    support/TarArchiveBuilder.cpp
    support/TempDirectory.cpp
)
target_include_directories(scrap_test_support PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(scrap_test_support PRIVATE GTest::gtest)
scrap_apply_compile_settings(scrap_test_support WARNINGS_AS_ERRORS)

# A module's unit tests run in an executable that links that module alone,
# so a dependency the module does not declare fails to link there.
#
#   scrap_add_unit_test(<module> SOURCES <source>... [PROPERTIES <property> <value>...])
#
# The PROPERTIES are set on each test found in the executable.
function(scrap_add_unit_test module)
    cmake_parse_arguments(PARSE_ARGV 1 ARG "" "" "SOURCES;PROPERTIES")
    if(ARG_UNPARSED_ARGUMENTS)
        message(FATAL_ERROR "scrap_add_unit_test: unknown arguments: ${ARG_UNPARSED_ARGUMENTS}")
    endif()

    set(target scrap_gtest_${module})
    add_executable(${target} ${ARG_SOURCES})
    target_link_libraries(${target} PRIVATE
        scrap_${module}
        scrap_test_support
        GTest::gtest_main
    )
    scrap_apply_compile_settings(${target} WARNINGS_AS_ERRORS)
    if(ARG_PROPERTIES)
        gtest_discover_tests(${target} PROPERTIES ${ARG_PROPERTIES})
    else()
        gtest_discover_tests(${target})
    endif()
endfunction()

# A test that waits on a program its time limit should stop waits on events
# alone, so a limit that no longer stops it would leave the test waiting; the
# limit ends such a wait.
scrap_add_unit_test(command SOURCES
    unit/command/CommonTypesTest.cpp
    unit/command/CommandCatalogTest.cpp
    unit/command/CLI11ParserAdapterTest.cpp
    unit/command/DefaultHelpRendererTest.cpp
    unit/command/DescriptionRequestTest.cpp
    unit/command/DefaultVersionRendererTest.cpp
    unit/command/DependencyDiagnosticTest.cpp
    unit/command/DependencyEditTextTest.cpp
    unit/command/DependencyFetchTest.cpp
    unit/command/EnvironmentTextTest.cpp
    unit/command/FormatTextTest.cpp
    unit/command/BuildProgressTest.cpp
    unit/command/DependencyResolutionTest.cpp
    unit/command/DependencySourceOptionsTest.cpp
    unit/command/DependencyUpdateTextTest.cpp
    unit/command/DependencyWarningsTest.cpp
    unit/command/BuiltinCommandResolverTest.cpp
    unit/command/CheckTextTest.cpp
    unit/command/CmakeTextTest.cpp
    unit/command/ExternalCommandResolverTest.cpp
    unit/command/ExternalInvocationTest.cpp
    unit/command/GitStoreTextTest.cpp
    unit/command/HelpRequestTest.cpp
    unit/command/ManifestChangeTest.cpp
    unit/command/MetadataProtocolDescriberTest.cpp
    unit/command/PrintableTextTest.cpp
    unit/command/ProjectCommandResolverTest.cpp
    unit/command/ProjectBuildTest.cpp
    unit/command/ProjectDiagnosticTest.cpp
    unit/command/ProjectPathsTest.cpp
    unit/command/ProjectPathsTextTest.cpp
    unit/command/RuntimeEnvironmentFactoryTest.cpp
    unit/command/ToolchainDiagnosticTest.cpp
    unit/command/ToolchainIndexDiagnosticTest.cpp
    unit/command/ToolchainIndexLocationTest.cpp
    unit/command/ToolchainInstallDiagnosticTest.cpp
    unit/command/ToolchainListingTest.cpp
    unit/command/ToolchainListingTableTest.cpp
    unit/command/ToolchainLockTest.cpp
    unit/command/NameAfterUninstallTest.cpp
    unit/command/RemoteListingTest.cpp
    unit/command/RemoteListingTextTest.cpp
    unit/command/StartFailureTextTest.cpp
    unit/command/StatusWarningTextTest.cpp
    unit/command/DiagnosticTest.cpp
    unit/command/DisplayWidthTest.cpp
    unit/command/TextColumnsTest.cpp
    unit/command/Utf8Test.cpp
    unit/command/ToolOutputTest.cpp
    unit/command/ToolTextTest.cpp
    unit/command/ToolchainUninstallTextTest.cpp
    unit/command/UrlStoreTextTest.cpp
    unit/command/WarningKeepingRunnerTest.cpp
    unit/command/ToolchainDetailsTest.cpp
    unit/command/ToolchainDetailsTextTest.cpp
    unit/command/IndexUpdateReportTest.cpp
    unit/command/ApplicationTest.cpp
    PROPERTIES TIMEOUT 60
)

# A program the process tests run to leave the process group it starts in; no
# command every system has does that.
add_executable(scrap_test_leave_group support/LeaveGroup.cpp)
scrap_apply_compile_settings(scrap_test_leave_group WARNINGS_AS_ERRORS)

# The process tests wait on events in the same way.
scrap_add_unit_test(process SOURCES
    unit/process/CurrentExecutableTest.cpp
    unit/process/ExecutableFileTest.cpp
    unit/process/ProgramReplacementTest.cpp
    unit/process/SubprocessTest.cpp
    PROPERTIES TIMEOUT 60
)
target_compile_definitions(scrap_gtest_process PRIVATE
    SCRAP_TEST_LEAVE_GROUP="$<TARGET_FILE:scrap_test_leave_group>"
    SCRAP_TEST_PROCESS_PROGRAM="$<TARGET_FILE:scrap_gtest_process>"
)
add_dependencies(scrap_gtest_process scrap_test_leave_group)

scrap_add_unit_test(toolchain SOURCES
    unit/toolchain/CommandArgumentTest.cpp
    unit/toolchain/CompilerIdentityTest.cpp
    unit/toolchain/CompilerMacrosTest.cpp
    unit/toolchain/GlobalConfigFileTest.cpp
    unit/toolchain/GlobalConfigTest.cpp
    unit/toolchain/HostEnvironmentTest.cpp
    unit/toolchain/HostGlibcTest.cpp
    unit/toolchain/IndexChangesTest.cpp
    unit/toolchain/IngotSelectionTest.cpp
    unit/toolchain/InstallRecordTest.cpp
    unit/toolchain/InstalledToolchainTest.cpp
    unit/toolchain/MacSdkTest.cpp
    unit/toolchain/MacSdkVersionTest.cpp
    unit/toolchain/ScrapHomeLayoutTest.cpp
    unit/toolchain/StatusWarningTest.cpp
    unit/toolchain/SystemArchiverTest.cpp
    unit/toolchain/SystemCompilerTest.cpp
    unit/toolchain/ToolchainChoiceTest.cpp
    unit/toolchain/ToolchainIndexParserTest.cpp
    unit/toolchain/ToolchainNameTest.cpp
    unit/toolchain/ToolchainSpecifierTest.cpp
    unit/toolchain/ToolchainVersionTest.cpp
)

# The compiler of this tree is asked which SDK it uses, as PATH may hold none.
target_compile_definitions(scrap_gtest_toolchain PRIVATE
    SCRAP_TEST_CXX="${CMAKE_CXX_COMPILER}"
)

scrap_add_unit_test(environment SOURCES
    unit/environment/EnvironmentRecordFileTest.cpp
    unit/environment/EnvironmentRecordTest.cpp
)

scrap_add_unit_test(file SOURCES
    unit/file/FileLockTest.cpp
    unit/file/MirrorTreeTest.cpp
    unit/file/StagedFileTest.cpp
    unit/file/WholeFileTest.cpp
    unit/file/WorkDirectoryTest.cpp
)

scrap_add_unit_test(digest SOURCES
    unit/digest/DigestTextTest.cpp
    unit/digest/Sha256FileTest.cpp
    unit/digest/Sha256Test.cpp
)

scrap_add_unit_test(tar SOURCES
    unit/tar/DecodedExtractTest.cpp
    unit/tar/TarErrorTextTest.cpp
    unit/tar/TarExtractorTest.cpp
    unit/tar/TarPathTest.cpp
    unit/tar/TarReaderTest.cpp
)

scrap_add_unit_test(json SOURCES
    unit/json/JsonParserTest.cpp
    unit/json/JsonTextTest.cpp
    unit/json/JsonValueTest.cpp
)

scrap_add_unit_test(xz SOURCES
    unit/xz/XzFileTest.cpp
)

scrap_add_unit_test(archive SOURCES
    unit/archive/ArchiveTest.cpp
)

scrap_add_unit_test(gz SOURCES
    unit/gz/GzFileTest.cpp
)

# The fetch tests wait on a server that stalls and on a real host; a transfer
# whose limits no longer stop it would leave them waiting.
scrap_add_unit_test(fetch SOURCES
    unit/fetch/CertificateBundleTest.cpp
    unit/fetch/UrlFetchTest.cpp
    unit/fetch/UrlFetchOverTheNetworkTest.cpp
    unit/fetch/UrlPolicyTest.cpp
    PROPERTIES TIMEOUT 120
)

# The CMake tests build small projects with the CMake on PATH.
scrap_add_unit_test(cmake SOURCES
    unit/cmake/CmakeBuildTest.cpp
    unit/cmake/CmakeProject.cpp
    unit/cmake/ConfigureCommandTest.cpp
    unit/cmake/InstalledLibrariesTest.cpp
    unit/cmake/ToolchainFileTest.cpp
)

# The projects these tests build are built with the compilers of this tree, as
# PATH may hold none.
target_compile_definitions(scrap_gtest_cmake PRIVATE
    SCRAP_TEST_CXX="${CMAKE_CXX_COMPILER}"
    SCRAP_TEST_CC="${CMAKE_C_COMPILER}"
)

# The git tests fetch from repositories on disk.
scrap_add_unit_test(git SOURCES
    unit/git/GitFetchTest.cpp
    unit/git/SubmodulesTest.cpp
)

scrap_add_unit_test(registry SOURCES
    unit/registry/BearerChallengeTest.cpp
    unit/registry/IngotLocationTest.cpp
    unit/registry/IngotManifestTest.cpp
    unit/registry/RegistryFetchTest.cpp
    unit/registry/TokenRequestTest.cpp
    PROPERTIES TIMEOUT 120
)

scrap_add_unit_test(install SOURCES
    unit/install/IndexCopyTest.cpp
    unit/install/IngotInstallerTest.cpp
    unit/install/IngotUnpackTest.cpp
    unit/install/ToolchainRemovalTest.cpp
    unit/install/UnpackedToolchainTest.cpp
    PROPERTIES TIMEOUT 120
)

scrap_add_unit_test(store SOURCES
    unit/store/GitStoreTest.cpp
    unit/store/UrlStoreTest.cpp
    PROPERTIES TIMEOUT 120
)

scrap_add_unit_test(project SOURCES
    unit/project/DependencyGraphTest.cpp
    unit/project/DependencyParserTest.cpp
    unit/project/DependencyUseTest.cpp
    unit/project/DirectoryWalkTest.cpp
    unit/project/DiskProjectFileSystemTest.cpp
    unit/project/FileSelectionTest.cpp
    unit/project/FormattedFilesTest.cpp
    unit/project/LockfileTest.cpp
    unit/project/ManifestEditTest.cpp
    unit/project/ManifestParserTest.cpp
    unit/project/ManifestSearch.cpp
    unit/project/ProjectCreatorTest.cpp
    unit/project/ProjectLoaderTest.cpp
    unit/project/ProjectLocatorTest.cpp
    unit/project/SourceCollectorTest.cpp
    unit/project/TargetResolverTest.cpp
)

scrap_add_unit_test(mold SOURCES
    unit/mold/ChannelDirectoryTest.cpp
    unit/mold/MoldCheckTest.cpp
    unit/mold/MoldParserTest.cpp
)

scrap_add_unit_test(mold_command SOURCES
    unit/command/mold/MoldCheckTextTest.cpp
)

scrap_add_unit_test(tool SOURCES
    unit/tool/ExternalToolTest.cpp
)

scrap_add_unit_test(format SOURCES
    unit/format/ClangFormatTest.cpp
)

# A test that analyzes files at once waits on events alone, so an analysis
# that runs them one at a time would leave it waiting; the limit ends such a
# wait.
scrap_add_unit_test(check SOURCES
    unit/check/ClangTidyTest.cpp
    unit/check/ParallelAnalysisTest.cpp
    PROPERTIES TIMEOUT 60
)

scrap_add_unit_test(compile SOURCES
    unit/compile/CompilationDatabaseTest.cpp
    unit/compile/CompilePlannerTest.cpp
    unit/compile/CompilerDiagnosticsTest.cpp
    unit/compile/CompilerDriverTest.cpp
    unit/compile/DependencyFileTest.cpp
    unit/compile/HeaderSearchTest.cpp
    unit/compile/IncludeDirectivesTest.cpp
    unit/compile/WarningErrorsTest.cpp
)

# A test that runs steps at once waits on events alone, so a build that runs
# them one at a time would leave it waiting; the limit ends such a wait.
scrap_add_unit_test(build SOURCES
    unit/build/BuildLockTest.cpp
    unit/build/BuildOutputTest.cpp
    unit/build/BuildStepsTest.cpp
    unit/build/ParallelismTest.cpp
    unit/build/ProgramStepRunnerTest.cpp
    unit/build/StepHistoryTest.cpp
    unit/build/StepObservationTest.cpp
    unit/build/StepRecordTest.cpp
    PROPERTIES TIMEOUT 60
)

# --- CLI end-to-end tests (spawns the built scrap binary as a subprocess) ---
add_executable(scrap_e2e
    e2e/CliE2ETest.cpp
)

# The e2e tests build a project with the compilers this tree was built with:
# the fixed PATH they give the child holds no compiler of its own.
target_compile_definitions(scrap_e2e PRIVATE
    SCRAP_BINARY_PATH="$<TARGET_FILE:scrap>"
    SCRAP_MOLD_BINARY_PATH="$<TARGET_FILE:scrap-mold>"
    SCRAP_TEST_CXX="${CMAKE_CXX_COMPILER}"
    SCRAP_TEST_CC="${CMAKE_C_COMPILER}"
)

target_link_libraries(scrap_e2e PRIVATE
    scrap_digest
    scrap_test_support
    GTest::gtest_main
)
scrap_apply_compile_settings(scrap_e2e WARNINGS_AS_ERRORS)

# The e2e tests spawn the binaries themselves, so they must be built first.
add_dependencies(scrap_e2e scrap scrap-mold)

gtest_discover_tests(scrap_e2e PROPERTIES LABELS e2e)

# --- CMake module tests (run in script mode) ---
#
# The version is resolved at configure time, so the logic behind it cannot be
# reached from a C++ test; the e2e check only confirms that whatever the
# configure produced is what the binary prints.
add_test(NAME ProjectVersionTest
    COMMAND ${CMAKE_COMMAND}
        -D "SCRATCH_DIR=${CMAKE_CURRENT_BINARY_DIR}/version-test"
        -P ${CMAKE_CURRENT_SOURCE_DIR}/cmake/ProjectVersionTest.cmake
)
