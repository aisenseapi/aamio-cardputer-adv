#pragma once
#include "services.h"
#include <cstddef>

namespace adv {
enum class Job { None, Scan, Connect, Ask, Board, Check, Saved, Anchor, Local, Silent,
                 Play, Listen, Open, Read, Send, PlayContact, HearContact, JoinSaved,
                 CastText, CastContact, Create, Unlock, Poll, Hello, Pair, ChangeLock, ReplaceIdentity, NoLock, EnableLock, DisableLock };
struct Access {
    char names[7][33] = {};
    unsigned count = 0;
};
bool online();
bool busy();
bool begin(Job type, const char* input = "", const char* secret = "", unsigned mode = 0);
void cancel();
bool complete(Result& output, Access& access);
void status(char* dst, size_t size);
}  // namespace adv
