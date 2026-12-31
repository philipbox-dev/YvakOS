// ЫвакОС - окно SSH (app_ssh.cpp).
#pragma once
#include "desk.hpp"
#include "ssh_client.hpp"

namespace yvak::desk {
Window* launchSsh(sshc::Task& t);
}
