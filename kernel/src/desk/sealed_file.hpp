// ЫвакОС - файл под паролем на диске: ключ, запись с заменой, чтение (формат в lib/sealed.hpp).
#pragma once
#include "desk.hpp"
#include "../lib/sealed.hpp"

namespace yvak::desk {
struct SealKey {
    sealed::Params params;
    u8 key[sealed::KEY] = {};
    bool ready = false;
    void forget() { sealed::wipe(key, sizeof(key)); ready = false; }
};
// Новый ключ с новой солью. Считается около 0,1 с.
bool sealNew(const char* pass, SealKey& k);

// buf: HEAD свободных байт и len байт данных. После записи в buf шифр. Прежний файл цел, пока
// новый не записан до конца.
bool sealSave(fs::Node* dir, const char* name, u8* buf, u64 len, const SealKey& k);

enum SealResult { SEAL_OK, SEAL_NONE, SEAL_WRONG, SEAL_BROKEN, SEAL_NOMEM };
bool sealExists(fs::Node* dir, const char* name);
// pass - пробовать пароль, nullptr - ключ уже есть. out освобождать через freeSecret.
SealResult sealLoad(fs::Node* dir, const char* name, const char* pass, SealKey& k, u8*& out, u64& len);
void freeSecret(void* p, u64 n);
}
