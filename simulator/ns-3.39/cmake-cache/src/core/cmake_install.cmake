# Install script for directory: /home/arnav/ns-allinone-3.39/ns-3.39/src/core

# Set the install prefix
if(NOT DEFINED CMAKE_INSTALL_PREFIX)
  set(CMAKE_INSTALL_PREFIX "/usr/local")
endif()
string(REGEX REPLACE "/$" "" CMAKE_INSTALL_PREFIX "${CMAKE_INSTALL_PREFIX}")

# Set the install configuration name.
if(NOT DEFINED CMAKE_INSTALL_CONFIG_NAME)
  if(BUILD_TYPE)
    string(REGEX REPLACE "^[^A-Za-z0-9_]+" ""
           CMAKE_INSTALL_CONFIG_NAME "${BUILD_TYPE}")
  else()
    set(CMAKE_INSTALL_CONFIG_NAME "default")
  endif()
  message(STATUS "Install configuration: \"${CMAKE_INSTALL_CONFIG_NAME}\"")
endif()

# Set the component getting installed.
if(NOT CMAKE_INSTALL_COMPONENT)
  if(COMPONENT)
    message(STATUS "Install component: \"${COMPONENT}\"")
    set(CMAKE_INSTALL_COMPONENT "${COMPONENT}")
  else()
    set(CMAKE_INSTALL_COMPONENT)
  endif()
endif()

# Install shared libraries without execute permission?
if(NOT DEFINED CMAKE_INSTALL_SO_NO_EXE)
  set(CMAKE_INSTALL_SO_NO_EXE "1")
endif()

# Is this installation the result of a crosscompile?
if(NOT DEFINED CMAKE_CROSSCOMPILING)
  set(CMAKE_CROSSCOMPILING "FALSE")
endif()

# Set path to fallback-tool for dependency-resolution.
if(NOT DEFINED CMAKE_OBJDUMP)
  set(CMAKE_OBJDUMP "/usr/bin/objdump")
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
  if(EXISTS "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-core-default.so" AND
     NOT IS_SYMLINK "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-core-default.so")
    file(RPATH_CHECK
         FILE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-core-default.so"
         RPATH "/usr/local/lib:$ORIGIN/:$ORIGIN/../lib")
  endif()
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/lib" TYPE SHARED_LIBRARY FILES "/home/arnav/ns-allinone-3.39/ns-3.39/build/lib/libns3.39-core-default.so")
  if(EXISTS "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-core-default.so" AND
     NOT IS_SYMLINK "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-core-default.so")
    file(RPATH_CHANGE
         FILE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-core-default.so"
         OLD_RPATH "/home/arnav/ns-allinone-3.39/ns-3.39/build/lib:"
         NEW_RPATH "/usr/local/lib:$ORIGIN/:$ORIGIN/../lib")
    if(CMAKE_INSTALL_DO_STRIP)
      execute_process(COMMAND "/usr/bin/strip" "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-core-default.so")
    endif()
  endif()
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/include/ns3" TYPE FILE FILES
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/int64x64-128.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/example-as-test.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/helper/csv-reader.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/helper/event-garbage-collector.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/helper/random-variable-stream-helper.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/abort.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/ascii-file.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/ascii-test.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/assert.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/attribute-accessor-helper.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/attribute-construction-list.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/attribute-container.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/attribute-helper.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/attribute.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/boolean.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/breakpoint.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/build-profile.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/calendar-scheduler.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/callback.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/command-line.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/config.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/default-deleter.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/default-simulator-impl.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/deprecated.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/des-metrics.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/double.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/enum.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/event-id.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/event-impl.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/fatal-error.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/fatal-impl.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/fd-reader.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/environment-variable.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/global-value.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/hash-fnv.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/hash-function.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/hash-murmur3.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/hash.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/heap-scheduler.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/int-to-type.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/int64x64-double.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/int64x64.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/integer.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/length.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/list-scheduler.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/log-macros-disabled.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/log-macros-enabled.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/log.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/make-event.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/map-scheduler.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/math.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/names.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/node-printer.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/nstime.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/object-base.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/object-factory.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/object-map.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/object-ptr-container.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/object-vector.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/object.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/pair.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/pointer.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/priority-queue-scheduler.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/ptr.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/random-variable-stream.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/rng-seed-manager.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/rng-stream.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/scheduler.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/show-progress.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/simple-ref-count.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/simulation-singleton.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/simulator-impl.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/simulator.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/singleton.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/string.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/synchronizer.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/system-path.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/system-wall-clock-ms.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/system-wall-clock-timestamp.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/test.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/time-printer.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/timer-impl.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/timer.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/trace-source-accessor.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/traced-callback.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/traced-value.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/trickle-timer.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/tuple.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/type-id.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/type-name.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/type-traits.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/uinteger.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/unused.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/valgrind.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/vector.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/warnings.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/watchdog.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/realtime-simulator-impl.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/wall-clock-synchronizer.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/val-array.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/core/model/matrix-array.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/build/include/ns3/config-store-config.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/build/include/ns3/core-config.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/build/include/ns3/core-module.h"
    )
endif()

if(NOT CMAKE_INSTALL_LOCAL_ONLY)
  # Include the install script for each subdirectory.
  include("/home/arnav/ns-allinone-3.39/ns-3.39/cmake-cache/src/core/examples/cmake_install.cmake")

endif()

string(REPLACE ";" "\n" CMAKE_INSTALL_MANIFEST_CONTENT
       "${CMAKE_INSTALL_MANIFEST_FILES}")
if(CMAKE_INSTALL_LOCAL_ONLY)
  file(WRITE "/home/arnav/ns-allinone-3.39/ns-3.39/cmake-cache/src/core/install_local_manifest.txt"
     "${CMAKE_INSTALL_MANIFEST_CONTENT}")
endif()
