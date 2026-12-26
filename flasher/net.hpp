// Скачивание по HTTPS средствами системы: WinHTTP или libcurl.
#pragma once
#include <cstdint>
#include <functional>
#include <string>

namespace net {
struct Reply { int status = 0; uint64_t length = 0; };          // length - сколько придёт в этом ответе
// Куски отдаются в sink, false - прервать. from > 0 просит продолжить с этого места.
// Возвращает false, если связь не удалась; код ответа смотреть в reply.
bool get(const std::string& url, uint64_t from, Reply& reply, const std::function<bool(const void*, size_t)>& sink);
std::string text(const std::string& url);                       // пусто - не вышло
constexpr size_t TEXT_MAX = 1 << 20;
}
