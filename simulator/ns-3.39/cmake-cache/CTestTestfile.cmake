# CMake generated Testfile for 
# Source directory: /home/arnav/ns-allinone-3.39/ns-3.39
# Build directory: /home/arnav/ns-allinone-3.39/ns-3.39/cmake-cache
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(ctest-stdlib_pch_exec "ns3.39-stdlib_pch_exec-default")
set_tests_properties(ctest-stdlib_pch_exec PROPERTIES  WORKING_DIRECTORY "/home/arnav/ns-allinone-3.39/ns-3.39/cmake-cache/" _BACKTRACE_TRIPLES "/home/arnav/ns-allinone-3.39/ns-3.39/build-support/macros-and-definitions.cmake;1584;add_test;/home/arnav/ns-allinone-3.39/ns-3.39/build-support/macros-and-definitions.cmake;1501;set_runtime_outputdirectory;/home/arnav/ns-allinone-3.39/ns-3.39/CMakeLists.txt;147;process_options;/home/arnav/ns-allinone-3.39/ns-3.39/CMakeLists.txt;0;")
subdirs("src")
subdirs("examples")
subdirs("scratch")
subdirs("utils")
