// ЫвакОС - scp: копирование файлов и папок через SFTP.
#pragma once
#include "ssh_client.hpp"
#include "../net/ssh/sftp.hpp"

namespace yvak::desk::sshc {
using Say = void (*)(void* ctx, const char* text);
// Всё задание целиком. false - что-то не скопировалось, первая причина в note.
bool copyFiles(const Task& t, net::ssh::sftp::Pipe& p, Say say, void* ctx, char* note, int cap);
}
