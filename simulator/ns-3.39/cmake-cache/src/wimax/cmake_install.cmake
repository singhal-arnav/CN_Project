# Install script for directory: /home/arnav/ns-allinone-3.39/ns-3.39/src/wimax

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
  if(EXISTS "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-wimax-default.so" AND
     NOT IS_SYMLINK "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-wimax-default.so")
    file(RPATH_CHECK
         FILE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-wimax-default.so"
         RPATH "/usr/local/lib:$ORIGIN/:$ORIGIN/../lib")
  endif()
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/lib" TYPE SHARED_LIBRARY FILES "/home/arnav/ns-allinone-3.39/ns-3.39/build/lib/libns3.39-wimax-default.so")
  if(EXISTS "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-wimax-default.so" AND
     NOT IS_SYMLINK "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-wimax-default.so")
    file(RPATH_CHANGE
         FILE "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-wimax-default.so"
         OLD_RPATH "/home/arnav/ns-allinone-3.39/ns-3.39/build/lib:"
         NEW_RPATH "/usr/local/lib:$ORIGIN/:$ORIGIN/../lib")
    if(CMAKE_INSTALL_DO_STRIP)
      execute_process(COMMAND "/usr/bin/strip" "$ENV{DESTDIR}${CMAKE_INSTALL_PREFIX}/lib/libns3.39-wimax-default.so")
    endif()
  endif()
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
endif()

if(CMAKE_INSTALL_COMPONENT STREQUAL "Unspecified" OR NOT CMAKE_INSTALL_COMPONENT)
  file(INSTALL DESTINATION "${CMAKE_INSTALL_PREFIX}/include/ns3" TYPE FILE FILES
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/helper/wimax-helper.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/wimax-channel.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/wimax-net-device.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bs-net-device.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/ss-net-device.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/cid.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/cid-factory.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/ofdm-downlink-frame-prefix.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/wimax-connection.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/ss-record.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/mac-messages.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/dl-mac-messages.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/ul-mac-messages.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/wimax-phy.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/simple-ofdm-wimax-phy.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/simple-ofdm-wimax-channel.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/send-params.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/service-flow.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/ss-manager.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/connection-manager.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/wimax-mac-header.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/wimax-mac-queue.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/crc8.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/service-flow-manager.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bs-uplink-scheduler.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bs-uplink-scheduler-simple.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bs-uplink-scheduler-mbqos.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bs-uplink-scheduler-rtps.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/ul-job.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bs-scheduler.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bs-scheduler-simple.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bs-scheduler-rtps.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/service-flow-record.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/snr-to-block-error-rate-record.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/snr-to-block-error-rate-manager.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/simple-ofdm-send-param.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/ss-service-flow-manager.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bs-service-flow-manager.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/cs-parameters.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/ipcs-classifier-record.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/wimax-tlv.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/ipcs-classifier.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/bvec.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/src/wimax/model/wimax-mac-to-mac-header.h"
    "/home/arnav/ns-allinone-3.39/ns-3.39/build/include/ns3/wimax-module.h"
    )
endif()

if(NOT CMAKE_INSTALL_LOCAL_ONLY)
  # Include the install script for each subdirectory.
  include("/home/arnav/ns-allinone-3.39/ns-3.39/cmake-cache/src/wimax/examples/cmake_install.cmake")

endif()

string(REPLACE ";" "\n" CMAKE_INSTALL_MANIFEST_CONTENT
       "${CMAKE_INSTALL_MANIFEST_FILES}")
if(CMAKE_INSTALL_LOCAL_ONLY)
  file(WRITE "/home/arnav/ns-allinone-3.39/ns-3.39/cmake-cache/src/wimax/install_local_manifest.txt"
     "${CMAKE_INSTALL_MANIFEST_CONTENT}")
endif()
