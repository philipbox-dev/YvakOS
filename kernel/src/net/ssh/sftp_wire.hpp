// ЫвакОС - SFTP: номера пакетов и запись свойств файла, общее для клиента и сервера.
#pragma once
#include "sftp.hpp"

namespace yvak::net::ssh::sftp {
enum Packet : u8 {
    P_INIT = 1, P_VERSION, P_OPEN, P_CLOSE, P_READ, P_WRITE, P_LSTAT, P_FSTAT, P_SETSTAT, P_FSETSTAT, P_OPENDIR, P_READDIR,
    P_REMOVE, P_MKDIR, P_RMDIR, P_REALPATH, P_STAT, P_RENAME,
    P_STATUS = 101, P_HANDLE, P_DATA, P_NAME, P_ATTRS, P_EXTENDED = 200,
};
enum : u32 { A_SIZE = 1, A_OWNER = 2, A_PERM = 4, A_TIME = 8, A_MORE = 0x80000000u };
constexpr u32 T_DIR = 0040000, T_FILE = 0100000, T_MASK = 0170000;

inline void putAttr(Buf& b, const Attr& a) {
    b.num(A_SIZE | A_OWNER | A_PERM | A_TIME);
    b.num64(a.size); b.num(a.uid); b.num(a.gid);
    b.num((a.mode & 07777) | (a.dir ? T_DIR : T_FILE));
    b.num(a.mtime); b.num(a.mtime);
}
inline u32 getAttr(Reader& r, Attr& a) {
    u32 f = r.num();
    if (f & A_SIZE) a.size = r.num64();
    if (f & A_OWNER) { a.uid = r.num(); a.gid = r.num(); }
    if (f & A_PERM) { u32 m = r.num(); a.mode = m & 07777; a.dir = (m & T_MASK) == T_DIR; }
    if (f & A_TIME) { r.num(); a.mtime = r.num(); }
    if (f & A_MORE) for (u32 k = r.num(); k && r.ok; --k) { r.str(); r.str(); }
    return f;
}
}
