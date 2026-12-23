// SPDX-License-Identifier: MIT
#pragma once
#include <cstddef>
#include <cstdint>

namespace adv {
struct Result;

// Call network operations and signed Earshot helpers from the sole app
// worker. Read the contact/sender and close only while the worker is idle.
// No implicit send or pairing. Review the entire public key before sending.
namespace inbox {
constexpr size_t contactSize = 65;  // address, space, public key and NUL
constexpr size_t packetSize = 124;
void open(Result& out);
bool contact(char* out65);
// An open mailbox generation never reuses another session's visible QR.
uint32_t generation();
unsigned secondsLeft();
unsigned invitations(const char* from = nullptr);

bool valid(const char* contact);
void send(const char* contact, const char* text, Result& out, uint32_t cardUntil = 0);
void receive(Result& out);
void receivePair(Result& out);
// Only the count may be sampled during an active job. Reading a queued
// message is an explicit local action, including when Wi-Fi is unavailable.
unsigned unread();
bool readAlert(Result& out);
bool pairPending();
bool sender(char* out65);  // reply contact from the most recent successful read
bool contactPacket(uint8_t* out124);
bool parsePacket(const uint8_t* data, size_t size, char* out65);
// Poll only stages results. Accept them on the UI thread after job completion.
struct Invite {
    char post[65], from[44], address[21], prefix[9], message[161];
    int until;
};
void poll(Result& out);
// One worker, one HTTPS request at a time. Accept pokes with takePoll()
// after completion. Authenticated text stays in RAM until explicitly read.
void live(Result& out);
unsigned takePoll();
bool pending(Invite& out);
bool invitation(unsigned index, Invite& out);
void dismiss(const char* id);
void answer(const char* id, Result& out);
const char* pairing();
const char* digits();
const char* pairingPeer();
void pairStep(const char* action, const char* digits, Result& out);
void useDevice();  // after explicit confirmation and successful unlock only
void close();  // clear the session, never erase the encrypted device record
}  // namespace inbox
}  // namespace adv
