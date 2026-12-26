// ЫвакОС - служба языковой модели: владеет моделью, чатами и рабочим потоком.

#pragma once
#include "../types.h"
#include "ykm.hpp"

namespace yvak::ai::service {
enum State {
    ST_ABSENT,
    ST_UNLOADED,
    ST_LOADING,
    ST_READY,
    ST_BUSY,
};

void setBlob(const u8* data, u64 size);

State state();
const char* error();
int  progressPercent();
const char* progressPhase();

bool requestLoad();
void requestUnload();
bool ask(const char* text);
void stop();

constexpr int MAX_CHATS = 6;

int  chatCount();
int  currentChat();
const char* chatTitle(int i);
bool chatRemembered(int i);
bool selectChat(int i);
bool newChat();
bool deleteChat(int i);

const char* transcript();
u32  transcriptLen();

bool saveChats();
void loadChats();

float temperature();
void  setTemperature(float t);

u32   temperatureTenths();
void  setTemperatureTenths(u32 t10);
u32   maxTokens();
void  setMaxTokens(u32 n);
const char* systemPrompt();
void  setSystemPrompt(const char* s);

u32 ctxUsed();
u32 ctxSize();
u64 weightBytes();
u64 runtimeBytes();
u64 msPerToken();
u64 tokensDone();
bool describe(u32& layers, u32& dModel, u32& heads, u32& vocab);
}
