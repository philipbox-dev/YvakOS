// ЫвакОС - "Сжать" и "Распаковать": архивы рядом с тем, что сжато.
#pragma once
#include "../fs/ramfs.hpp"

namespace yvak::desk {
// Архив <имя>.zip (или <имя> (2).zip) в той же папке. outName получает имя архива.
// false и текст в err, если не вышло: мало памяти, слишком много файлов, нельзя писать.
bool compressToZip(fs::Node* src, char* outName, int outCap, char* err, int errCap);

// Архивы, которые открываю: zip, 7z, rar (и многотомный), tar, tar.gz, tar.zst, а также одиночные .gz и .zst.
bool isArchiveName(const char* name);
// Распаковать рядом, в новую папку с именем архива (одиночный файл - прямо рядом).
// made - что появилось. false и текст в err, если не вышло совсем; если пропущена
// часть файлов, возвращает true, а в err пишет, сколько и почему.
// Архив лежит там, где писать нельзя (диск только для чтения) - распакуется в Загрузки.
bool unpackArchive(fs::Node* src, fs::Node*& made, char* err, int errCap);
}
