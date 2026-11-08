#pragma once

#include <cstdio>
#include <thread>

#define STRINGIZE(name) #name
#define CREATE_THREAD(function) std::thread([this] { function(); })
#define LOG_INFO(text) std::printf("%s\n", text)
