// ЫвакОС - данные Задач и Календаря (общие: календарь показывает сроки задач).
#pragma once
#include "../types.h"

namespace yvak::desk::data {
constexpr int MAX_TASKS = 400;
constexpr int MAX_LISTS = 24;
constexpr int MAX_EVENTS = 400;

struct Task {
    u32 id;
    int list;
    bool done;
    bool star;
    bool myDay;
    int due;
    u32 remind;
    bool reminded;
    u32 created, doneAt;
    char title[160];
    char notes[600];
};

struct Event {
    u32 id;
    int day;
    int start;
    int dur;
    int color;
    bool reminded;
    char title[120];
    char place[80];
};

void load();
void save();

int taskCount();
Task* task(int i);
Task* addTask(const char* title, int list);
void removeTask(u32 id);
Task* findTask(u32 id);

int listCount();
const char* listName(int i);
int addList(const char* name);
void renameList(int i, const char* name);
void removeList(int i);

int eventCount();
Event* event(int i);
Event* addEvent(int day, int start, int dur, const char* title);
void removeEvent(u32 id);

int today();
int dayOf(int y, int m, int d);
void dayDate(int day, int& y, int& m, int& d);
u32 nowLocal();
void dayText(int day, char* out);

void tick();
}
