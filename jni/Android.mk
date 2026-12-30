LOCAL_PATH := $(call my-dir)/..
include $(CLEAR_VARS)
LOCAL_MODULE := TreeFall
LOCAL_CPP_EXTENSION := .cpp
LOCAL_SRC_FILES := main.cpp mod/logger.cpp
LOCAL_C_INCLUDES := $(LOCAL_PATH)
LOCAL_CXXFLAGS += -O2 -DNDEBUG -std=c++17 -mfloat-abi=softfp -ffunction-sections -fdata-sections
LOCAL_LDFLAGS += -Wl,--gc-sections
LOCAL_LDLIBS += -llog
include $(BUILD_SHARED_LIBRARY)
