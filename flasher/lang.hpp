// Два языка: какой показать, решает язык системы.
#pragma once
#include <string>
extern bool g_english;
inline std::string L(const char* ru, const char* en) { return g_english ? en : ru; }
