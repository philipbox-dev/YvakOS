// ЫвакОС - файловая система: дерево узлов в памяти + снимок на разделе YVAK.

#pragma once
#include "../lib/mutex.hpp"
#include "../types.h"

namespace yvak::fs {
constexpr int NAME_MAX = 255;

enum NodeFlags : yvak::u8 {
    NF_VOLATILE = 1,
    NF_HIDDEN   = 2,
    NF_SYSTEM   = 4,
    NF_EXTERNAL = 8,
    NF_GONE     = 16,
    NF_MOUNT    = 32,
    NF_VIRTUAL  = 64,
    NF_BORROWED = 128,  // data - чужая память (модуль загрузчика): не освобождать, копия при записи
};

enum : yvak::u16 {
    M_X = 1, M_W = 2, M_R = 4,
    M_STICKY = 01000,
    M_PERM = 07777,
    M_CHR = 0020000,
    M_BLK = 0060000,
    M_TYPE = 0170000,
};
constexpr yvak::u16 UID_ROOT = 0;
constexpr yvak::u16 UID_USER = 1000;
// Хозяин чужих домашних папок, пока вошёл другой пользователь.
constexpr yvak::u16 UID_NEIGHBOUR = 1001;

struct Ext;

struct Node {
    char  name[NAME_MAX + 1];
    bool  isDir;
    yvak::u8 flags;
    yvak::u16 mode;
    yvak::u16 uid, gid;
    Node* parent;
    Node* firstChild;
    Node* nextSibling;
    char* data;
    yvak::u64 size;
    yvak::u64 cap;
    yvak::u32 mtime;
    yvak::u32 ctime;
    Ext*  ext;
};

void  init();
Node* root();
// Замок дерева: им защищены все функции fs:: (поток рабочего стола, Python, программы
// Linux). Повторный вход тем же потоком разрешён.
Mutex& treeLock();

Node* find(Node* dir, const char* name);
Node* resolve(const char* path, Node* cwd);

Node* lookup(const char* path, Node* cwd);
Node* mkdir(Node* dir, const char* name);
Node* mkdirs(const char* path);
Node* createFile(Node* dir, const char* name);
bool  write(Node* file, const char* data, yvak::u64 len, bool append);
// Повесить на файл чужие данные без копии: память модуля загрузчика живёт всю работу
// системы. Первая же запись в файл сделает свою копию.
bool  borrow(Node* file, const char* data, yvak::u64 len);
bool  remove(Node* node);
bool  rename(Node* node, const char* newName);
bool  move(Node* node, Node* newParent);
Node* copy(Node* node, Node* dstDir, const char* newName = nullptr);
bool  validName(const char* name);

Node* writePath(const char* path, const char* data, yvak::u64 len);

void  uniqueName(Node* dir, const char* base, const char* ext, char* out, int cap);
// Видео и фото получают дату и время, остальное номер: rocknroll_1.mp3.
void  downloadName(Node* dir, const char* name, char* out, int cap);

void  pathOf(Node* node, char* buf, yvak::u64 bufSize);
bool  isAncestor(Node* a, Node* n);
int   childCount(Node* dir);

yvak::u64 changeSeq();
// Изменения не будят автосохранение: файлы уедут со следующим снимком. Для кеша, который
// не жалко потерять, иначе каждая картинка в чате переписывала бы весь снимок.
void  setQuiet(bool on);
void  touch(Node* n);
yvak::u32 nowStamp();

bool  diskPresent();
bool  saveToDisk();
bool  loadFromDisk();

bool  mount(yvak::u64 firstLba, yvak::u64 lastLba);
bool  format(yvak::u64 firstLba, yvak::u64 lastLba);
bool  sync();
bool  mounted();

bool  autosave(yvak::u64 nowMs, yvak::u64 quietMs = 2000);
bool  unsaved();
yvak::u64 lastSaveMs();
bool  lastSaveOk();

struct Stats {
    yvak::u64 files;
    yvak::u64 dirs;
    yvak::u64 bytes;
    yvak::u64 persistBytes;
    yvak::u64 persistCap;
    yvak::u64 partBytes;
};
void stats(Stats* out);
// То же, но не ждёт замок ФС: false, если он занят (кто-то пишет на диск).
bool tryStats(Stats* out);
yvak::u64 subtreeBytes(Node* n);

bool  list(Node* dir);
// Прочитать сетевую папку заново: на сервере её меняют другие. Остальных папок не трогает.
bool  relist(Node* dir);
bool  load(Node* file);
// Копия содержимого в буфере heap::kmalloc, узел не меняется. Освобождать heap::kfree.
char* readTemp(Node* file, yvak::u64& n);
yvak::i64 readAt(Node* f, yvak::u64 off, void* buf, yvak::u64 len);
yvak::u64 sizeOf(Node* n);
bool  readOnly(Node* n);
bool  gone(Node* n);

Node* attachNode(Node* parent, const char* name, bool isDir, Node* last = nullptr);
// Папка, в которой создавать, удалять и переименовывать может только ядро (attachNode, detachNode).
void  setClosedDir(Node* dir);
bool  inClosedDir(Node* n);

// Права как в Unix. root может всё, кроме запуска файла без битов x.
bool  permits(Node* n, yvak::u16 uid, int bits);
bool  canCreateIn(Node* dir, yvak::u16 uid);
bool  canChange(Node* n, yvak::u16 uid);
bool  canWrite(Node* f, yvak::u16 uid);
// Владелец новых узлов: -1 значит как у папки.
void  setCreator(int uid);
int   creator();
void  modeString(Node* n, char out[11]);
void  chownTree(Node* n, yvak::u16 uid, yvak::u16 gid);

// Переносит в домашнюю папку то, что старые версии держали в корне.
void  migrateLegacy(Node* home);

// Кто хранит прежние версии файлов (desk/versions.cpp). Всё зовётся под замком дерева и должно
// быть быстрым: before - сейчас содержимое f заменят, removed - узел сейчас удалят.
struct Keeper {
    void (*before)(Node* f);
    void (*moved)(const char* from, const char* to);
    void (*removed)(Node* n);
};
void  setKeeper(const Keeper* k);
void  keepVersion(Node* f);          // для тех, кто заменяет файл переименованием

// Узлы на подключённых дисках (запись сразу на том).
bool  sameStore(Node* a, Node* b);
Node* extCreate(Node* dir, const char* name, bool isDir);
bool  extWrite(Node* f, const char* data, yvak::u64 len, bool append);
bool  extWriteFrom(Node* f, Node* src, yvak::u64 len);
bool  extRemove(Node* n);
bool  extRename(Node* n, const char* name);
bool  extMove(Node* n, Node* newParent);
void  detachNode(Node* n);

// Большой файл на том кусками, для копирования в фоне: место занимается в bigBegin,
// данные пишутся bigPart без общего замка ФС, файл получает их в bigCommit.
// Не дошло до конца - bigAbort отдаёт место.
struct BigWrite { void* v = nullptr; yvak::u64 loc = 0, len = 0; };
// Узел освобождают: кто читает его без общего замка, узнает об этом. Под treeLock.
void  nodeFreed(Node* n);
// Метка "этот узел сейчас читают без общего замка". Узел за это время могут освободить,
// трогать его после чтения можно, только если метка цела. Ставится и снимается под treeLock.
struct Reading {
    Node* node = nullptr;
    int slot = -1;
    bool begin(Node* n);
    bool end();                  // false - узла больше нет
};
// Загрузить файл в память без общего замка: begin под treeLock, run без него.
enum Loaded { LOADED, LOST, LOCKED_ONLY };       // LOST - файл удалили, LOCKED_ONLY - читать под замком
class LoadJob {
public:
    bool begin(Node* f);
    Loaded run();
    Node* node() const { return mark_.node; }    // после run; nullptr - файл удалили
private:
    Reading mark_;
    void* v_ = nullptr;
    yvak::u64 loc_ = 0, size_ = 0;
};
bool  bigBegin(Node* f, yvak::u64 len, BigWrite& b);
bool  bigPart(BigWrite& b, yvak::u64 off, const void* data, yvak::u64 n);
bool  bigCommit(Node* f, BigWrite& b);
void  bigAbort(BigWrite& b);
// Затереть нулями то место на диске, где файл лежит сейчас: обычная запись кладёт новое
// содержимое рядом, а старое остаётся в свободном месте. Только exFAT.
bool  wipeFile(Node* f);
}
