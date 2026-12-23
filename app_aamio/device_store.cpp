// SPDX-License-Identifier: MIT
#include "device_store.h"
#include <nvs.h>
#include <sodium.h>
#include <cstdio>
#include <cstring>

namespace adv::device {
namespace {
using Byte = unsigned char;
constexpr int variant = sodium_base64_VARIANT_URLSAFE_NO_PADDING;
constexpr char ns[] = "aamio_adv";
constexpr char slot[] = "device_v1";
// No pointers, length fields or native integers on flash. One authenticated
// NVS record avoids partially committed key/address book updates.
struct Book {
    Byte seed[32];
    Byte keys[maximum][32];
    Byte used;
};
struct Record {
    Byte salt[crypto_pwhash_SALTBYTES];
    Byte nonce[crypto_secretbox_NONCEBYTES];
    Byte box[sizeof(Book)+crypto_secretbox_MACBYTES];
};
// Strong passwords retain the exact R2 wire image. PIN records append a
// selector and require a different input length. Authentication always checks
// the boxed record. A modified selector cannot decrypt either format.
constexpr Byte pinFormat=0xa4, offFormat=0xe0;
// Explicit Off is plaintext with an accidental corruption check. This is
// neither authentication nor a built-in password. Different size and magic
// from legacy and PIN records. Never select it as a fallback.
struct OpenRecord { Byte magic[4]; Book book; Byte digest[32]; };
constexpr Byte offMagic[4]={'A','D','V','0'};
static_assert(sizeof(OpenRecord)==325);
struct Stored { Record data; Byte format; };
static_assert(sizeof(Book)==289 && sizeof(Record)==345 && sizeof(Stored)==346);
struct Wipe {
    void* p; size_t n;
    ~Wipe() { sodium_memzero(p,n); }
};
struct State {
    Book book;
    bool pin,off;
    Byte boxKey[crypto_secretbox_KEYBYTES], salt[crypto_pwhash_SALTBYTES];
    char pk[44], prefix[9];
};
State current{};
struct Handle {
    nvs_handle_t h{};
    ~Handle() { if (h) nvs_close(h); }
};
void encode(char* dst,const Byte* pk) {
    sodium_bin2base64(dst,44,pk,32,variant);
}
bool parseKey(const char* pub,Byte* out) {
    size_t got=0;
    if (!pub || std::strlen(pub)!=43 || sodium_base642bin(out,32,pub,43,nullptr,&got,nullptr,variant)!=0 ||
        got!=32 || crypto_core_ed25519_is_valid_point(out)!=1) return false;
    char canon[44]; encode(canon,out);
    return !std::strcmp(canon,pub);
}
Storage load(Stored& r, bool* invalid=nullptr) {
    if (invalid) *invalid=false;
    Handle h;
    auto rc=nvs_open(ns,NVS_READONLY,&h.h);
    if (rc==ESP_ERR_NVS_NOT_FOUND) return Storage::Empty;
    if (rc!=ESP_OK) return Storage::Error;
    size_t n=sizeof r;
    rc=nvs_get_blob(h.h,slot,&r,&n);
    if (rc==ESP_ERR_NVS_NOT_FOUND) return Storage::Empty;
    if (rc!=ESP_OK) return Storage::Error;
    // An I/O error is never permission to overwrite the profile. Only a
    // successfully read record with a malformed format is recoverable here.
    auto malformed=[&](){ if (invalid) *invalid=true; return Storage::Error; };
    if (n==sizeof(OpenRecord)) {
        OpenRecord open{};
        Wipe wipe{&open,sizeof open};
        std::memcpy(&open,&r,sizeof open);
        Byte digest[32];
        crypto_hash_sha256(digest,reinterpret_cast<const Byte*>(&open),sizeof open-sizeof digest);
        if (std::memcmp(open.magic,offMagic,sizeof offMagic) || open.book.used>maximum ||
            sodium_memcmp(digest,open.digest,sizeof digest)) return malformed();
        r.format=offFormat;
        return Storage::Locked;
    }
    if (n==sizeof(Record)) { r.format=0; return Storage::Locked; }
    return n==sizeof r && r.format==pinFormat ? Storage::Locked : malformed();
}
bool persist(const State& state) {
    Stored stored{},check{};
    Wipe wipe{&stored,sizeof stored},clear{&check,sizeof check};
    auto& r=stored.data;
    stored.format=state.pin ? pinFormat : 0;
    size_t size=state.pin ? sizeof(Stored) : sizeof(Record);
    if (state.off) {
        OpenRecord record{};
        Wipe erase{&record,sizeof record};
        std::memcpy(record.magic,offMagic,sizeof offMagic);
        record.book=state.book;
        crypto_hash_sha256(record.digest,reinterpret_cast<const Byte*>(&record),sizeof record-sizeof record.digest);
        size=sizeof record;
        std::memcpy(&stored,&record,size);
        stored.format=offFormat;
    } else {
        std::memcpy(r.salt,state.salt,sizeof r.salt);
        randombytes_buf(r.nonce,sizeof r.nonce);
        if (crypto_secretbox_easy(r.box,reinterpret_cast<const Byte*>(&state.book),
            sizeof(Book),r.nonce,state.boxKey)!=0) return false;
    }
    {
        Handle h;
        if (nvs_open(ns,NVS_READWRITE,&h.h)!=ESP_OK ||
            nvs_set_blob(h.h,slot,&stored,size)!=ESP_OK || nvs_commit(h.h)!=ESP_OK) return false;
    }
    return load(check)==Storage::Locked && sodium_memcmp(&stored,&check,sizeof stored)==0;
}
bool update(const char* pub,bool erase) {
    Byte pk[32];
    if (!unlocked() || !parseKey(pub,pk) || !std::strcmp(pub,current.pk)) return false;
    State next=current;
    Wipe wipe{&next,sizeof next};
    auto& b=next.book;
    unsigned i=0;
    while (i<b.used && std::memcmp(pk,b.keys[i],32)) ++i;
    if (erase) {
        if (i==b.used) return false;
        if (i+1<b.used) std::memmove(b.keys[i],b.keys[i+1],32*(b.used-i-1));
        sodium_memzero(b.keys[--b.used],32);
    } else {
        if (i<b.used) return true;
        if (b.used==maximum) return false;
        std::memcpy(b.keys[b.used++],pk,32);
    }
    if (!persist(next)) return false;
    current=next;
    return true;
}
}  // namespace

Storage storage(bool* pin,bool* off) {
    Stored r{};
    Wipe wipe{&r,sizeof r};
    const auto status=load(r);
    if (off) *off=status==Storage::Locked && r.format==offFormat;
    if (pin) *pin=status==Storage::Locked && r.format==pinFormat;
    return status;
}
bool damaged() {
    Stored value{};
    Wipe clear{&value,sizeof value};
    bool invalid=false;
    load(value,&invalid);
    return invalid;
}
bool unlocked() { return *current.pk!=0; }
const Byte* seed() { return unlocked()?current.book.seed:nullptr; }
const char* key() { return current.pk; }
bool publicBytes(uint8_t (&out)[32]) {
    return unlocked() && parseKey(current.pk,out);
}
const char* tag() { return current.prefix; }
void lock() { sodium_memzero(&current,sizeof current); }
namespace {
bool credential(const char* pass,bool pin) {
    if (!pass) return false;
    const size_t n=strnlen(pass,64);
    if (pin) return n==4 && std::strspn(pass,"0123456789")==4;
    if (n<16 || n>63 || std::strspn(pass," ")==n) return false;
    for (size_t i=0;i<n;i++) if (pass[i]<' ' || pass[i]>'~') return false;
    return true;
}
bool derive(State& target,const char* pass,bool pin,const Byte* salt) {
    if (!credential(pass,pin)) return false;
    target.pin=pin;
    target.off=false;
    if (salt) std::memcpy(target.salt,salt,sizeof target.salt);
    else randombytes_buf(target.salt,sizeof target.salt);
    // Existing constrained ADV profile. A four-digit PIN is convenience
    // access only and offers little protection against a flash reader.
    return crypto_pwhash(target.boxKey,sizeof target.boxKey,pass,std::strlen(pass),target.salt,
                         64,32768,crypto_pwhash_ALG_ARGON2ID13)==0;
}
bool decrypt(const Stored& stored, const char* pass, State& next) {
    const auto& r=stored.data;
    return stored.format!=offFormat && derive(next,pass,stored.format==pinFormat,r.salt) &&
        crypto_secretbox_open_easy(reinterpret_cast<Byte*>(&next.book),r.box,sizeof r.box,
                                   r.nonce,next.boxKey)==0 && next.book.used<=maximum;
}
bool loadIdentity(const char* pass,bool create,bool replaceOld,bool off=false,bool damagedOnly=false) {
    if (unlocked() || (!off && !pass) || sodium_init()<0) return false;
    State candidate{};
    Wipe wipe{&candidate,sizeof candidate};
    Stored stored{};
    Wipe clear{&stored,sizeof stored};
    bool invalid=false;
    const auto state=load(stored,&invalid);
    if (damagedOnly) {
        if (!create || !replaceOld || !invalid || state!=Storage::Error) return false;
    } else if (state!=(create && !replaceOld?Storage::Empty:Storage::Locked)) return false;
    if (create) {
        if (off) candidate.off=true;
        else if (!derive(candidate,pass,strnlen(pass,64)==4,nullptr)) return false;
        randombytes_buf(candidate.book.seed,sizeof candidate.book.seed);
    } else if (off) {
        if (stored.format!=offFormat) return false;
        OpenRecord open{};
        Wipe erase{&open,sizeof open};
        std::memcpy(&open,&stored,sizeof open);
        candidate.book=open.book;
        candidate.off=true;
    } else if (!decrypt(stored,pass,candidate)) return false;
    Byte pk[32],sk[64],hash[32];
    Wipe wipeKey{sk,sizeof sk};
    if (crypto_sign_seed_keypair(pk,sk,candidate.book.seed)!=0) return false;
    if (off) {
        if (sodium_is_zero(candidate.book.seed,32)) return false;
        for (unsigned i=0;i<candidate.book.used;++i) {
            auto key=candidate.book.keys[i];
            if (crypto_core_ed25519_is_valid_point(key)!=1 || !std::memcmp(pk,key,32)) return false;
            for (unsigned j=0;j<i;++j) if (!std::memcmp(key,candidate.book.keys[j],32)) return false;
        }
    }
    encode(candidate.pk,pk);
    crypto_hash_sha256(hash,pk,sizeof pk);
    sodium_bin2hex(candidate.prefix,sizeof candidate.prefix,hash,4);
    if (damagedOnly) {
        Stored again{};
        Wipe wipeAgain{&again,sizeof again};
        if (load(again,&invalid)!=Storage::Error || !invalid || sodium_memcmp(&again,&stored,sizeof stored)) return false;
    }
    if (create && !persist(candidate)) return false;
    current=candidate;
    return true;
}
} // namespace

bool unlock(const char* pass,bool create) {
    return loadIdentity(pass,create,false);
}
bool openOff(bool create) { return loadIdentity(nullptr,create,false,true); }
bool replace(const char* newPin,bool damagedOnly) {
    return credential(newPin,true) && loadIdentity(newPin,true,true,false,damagedOnly);
}
static bool rekey(const char* old,const char* next,bool fromOff,bool toOff) {
    if (!unlocked() || fromOff!=current.off || (!fromOff && !old) || (!toOff && !next)) return false;
    Stored stored{};
    State candidate{};
    Wipe wipe{&candidate,sizeof candidate},clear{&stored,sizeof stored};
    if (load(stored)!=Storage::Locked) return false;
    if (fromOff) {
        if (stored.format!=offFormat) return false;
        OpenRecord open{};
        Wipe erase{&open,sizeof open};
        std::memcpy(&open,&stored,sizeof open);
        candidate.book=open.book;
    } else if (!decrypt(stored,old,candidate)) return false;
    if (sodium_memcmp(&current.book,&candidate.book,sizeof(Book))) return false;
    if (toOff) {
        candidate.off=true;
        candidate.pin=false;
        sodium_memzero(candidate.boxKey,sizeof candidate.boxKey);
        sodium_memzero(candidate.salt,sizeof candidate.salt);
    } else if (!derive(candidate,next,strnlen(next,64)==4,nullptr)) return false;
    std::memcpy(candidate.pk,current.pk,sizeof candidate.pk);
    std::memcpy(candidate.prefix,current.prefix,sizeof candidate.prefix);
    // One replacement and readback. A failed commit may actually have
    // persisted. Do not allow contact updates under a possibly obsolete key.
    if (!persist(candidate)) { lock(); return false; }
    current=candidate;
    return true;
}
bool change(const char* old,const char* next) { return rekey(old,next,false,false); }
bool enable(const char* next) { return rekey(nullptr,next,true,false); }
bool disable(const char* old) { return rekey(old,nullptr,false,true); }
bool link(char* out) {
    return out && unlocked() && std::snprintf(out,79,"https://poke.aamio.at/%s#key=%s",tag(),key())==78;
}
unsigned count() { return current.book.used; }
bool contact(unsigned index,char* out) {
    if (!out || index>=count()) return false;
    encode(out,current.book.keys[index]); return true;
}
bool known(const char* pub) {
    Byte pk[32];
    if (!unlocked() || !parseKey(pub,pk)) return false;
    for (unsigned i=0;i<count();++i) if (!std::memcmp(pk,current.book.keys[i],32)) return true;
    return false;
}
bool add(const char* pub) { return update(pub,false); }
bool remove(const char* pub) { return update(pub,true); }
}
