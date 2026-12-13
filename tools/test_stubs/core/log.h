// stand-in for the runtime's log.h in tools/test_hotas.cpp
#pragma once
#include <cstdio>
#define LOGR(...) (std::printf("  log: " __VA_ARGS__), std::printf("\n"))
#define LOGE(...) LOGR(__VA_ARGS__)
