# Override the pinned source explicitly with FETCHCONTENT_SOURCE_DIR_XBE_SDK.
include(FetchContent)
FetchContent_Declare(xbe_sdk GIT_REPOSITORY https://github.com/falk/XboxXBERecomp.git GIT_TAG 92c1f5f4fbb955f4828a4f73c909985c1f25ede8)
FetchContent_MakeAvailable(xbe_sdk)
