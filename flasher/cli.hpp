#pragma once
#include <string>
#include <vector>
// Работа без окна. Возвращает код выхода, -1 - это не вызов из строки, нужно окно.
int runCli(const std::vector<std::string>& args);
