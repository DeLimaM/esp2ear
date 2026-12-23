cmake_minimum_required(VERSION 3.22)
# TINYUSB_DIR comes from build.sh.
set(EXTRA_COMPONENT_DIRS "$ENV{TINYUSB_DIR}" "$ENV{IDF_PATH}/examples/bluetooth/nimble/common/nimble_central_utils")
set(COMPONENTS main)
set(PROJECT_VER "1.0")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(esp2ear)
