/*
 * SPDX-FileCopyrightText: 2026 AI SENSE AS
 * SPDX-License-Identifier: MIT
 */
#include "app_aamio.h"
#include "icons.h"
#include "gps.h"
#include "proof.h"
#include "radio.h"
#include "bt_cast.h"
#include "alert_tone.h"
#include "screen.h"
#include "work.h"
#include "history.h"
#include "inbox.h"
#include "device_store.h"
#include <apps/utils/common.h>
#include <apps/utils/audio/audio.h>
#include <apps/utils/theme.h>
#include <hal.h>
#include <sodium.h>
#include <esp_heap_caps.h>
#include <nvs.h>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <new>

namespace {
using adv::Job;
enum class View { Menu, Tour, Guide, Edit, Review, Working, Output, Wifi, Networks, Remember,
                  Radio, Sound, Verify, History, QR, Options, Templates, Inbox, Cast, Pass, Pokes,
                  Invite, Pair, DeviceKey, Book, RemoveKey, MyAddress, Security, Reset, ResetAgain, NoLock, Drafts, Bt, LiveIntro };
enum class BtPage { Options, Consent, Sharing, Finding, Review, Problem };
constexpr int btKey = 0x0d; // USB HID J
enum class LockOp { Entry, Create, Pin, Strong, Off, Reset };
unsigned failures=0;
uint32_t failedAt=0; // RAM only, survives leaving and reopening this app.
bool authJob(Job j) {
    return j==Job::Create || j==Job::Unlock || j==Job::ChangeLock || j==Job::ReplaceIdentity ||
           j==Job::NoLock || j==Job::DisableLock || j==Job::EnableLock;
}
constexpr int pokeKey = 0x13; // USB HID P
constexpr int zeroKey = 0x1d; // USB HID Z
constexpr int compareKey = 0x0e; // USB HID K
enum class Field { Ask, Board, Id, Proof, Radio, Audio, Local, QR, SSID, Password, Contact, Sealed, Cast };
enum class Confirm { Ask, Broadcast, Location, Play, Listen, Draft, Anchor, Remove, Save,
                     Open, Peer, Send, PlayContact, HearContact, CastText, CastContact };
struct Guide { const char* name; const char* tip; const char* help; };
constexpr Guide guide[] = {
    {"Ask AI","1   Ask a question over Wi-Fi","Type a question or use Ctrl+T for ideas. Enter reviews it. A public hello connects you to the model."},
    {"ESP-NOW","2   Chat on the same channel","Nearby radios can read your text. Use the same channel. No delivery receipt. Enter to write."},
    {"Verifyum","3   Check an ID or URL","Q shows the checked proof. Last submission is yours. A draft needs the same text to resume."},
    {"Text QR","4   Show up to 78 bytes","Type text and press Enter. Anyone can read the QR. Never share a password this way."},
    {"Earshot","5   Send text as sound","Pick the same band on both devices. Start Listen first. Anyone close by can hear or decode your text."},
    {"Board","6   Read public posts","Read needs and offers. Enter a word or #tag to filter locally. Leave it empty to see recent posts."},
    {"Help","7   Browse the key guide","Use , and / to browse. Enter opens the tool. Tap Tab to toggle help or hold it for a quick look."},
    {"Local test","8   Check a local receipt","Two temporary peers on this ADV exchange a message and a receipt. It never leaves the device."},
    {"History","9   Reopen text and proof","Session entries clear on exit. Save selected text on a private SD card. V opens proof options."},
    {"Wi-Fi","W   Manage saved Wi-Fi","W scans if no network is saved. Choose 2.4 GHz. Enter connects once. Y saves."},
    {"Settings","S   Alerts, Wi-Fi, idle tips","A toggles live checks. M mutes alerts. Enter changes idle tips. G0 (Home) then Y exits."},
    {"Messages","M   Open a sealed inbox","N reads alerts. Use Ctrl+N while typing. Open the inbox for messages. P then L toggles live checks."},
    {"IR Cast","I   Aim at an IR receiver","Start the receiver. Aim the ADV at it. Text is public. M opens Messages for a contact."},
    {"BT Cast","J   Share or find nearby","Share your public key for 60s. On the other device use Find nearby. Compare all 11 groups."}
};
constexpr unsigned tools = sizeof(guide) / sizeof(guide[0]);
// Keep the five original NVS values stable while cycling in increasing order.
struct IdleDelay { unsigned seconds, code; };
constexpr IdleDelay delays[] = {{10,5},{15,0},{30,1},{45,6},{60,2},{90,7},
                                {120,3},{180,8},{300,9},{600,10},{900,11},{0,4}};
constexpr unsigned delayCount = sizeof delays / sizeof delays[0];
unsigned idleIndex(unsigned code) {
    for (unsigned i=0;i<delayCount;++i) if (delays[i].code==code) return i;
    return 2; // 30 seconds for missing or unknown values
}
constexpr const char* bands[] = {"Audible","High","Ultra"};
constexpr const char* fields[] = {"Ask AI","Board filter","Verifyum ID","Proof text","ESP-NOW",
    "Play text","Local test","Text QR","Network name","Wi-Fi password","Contact","Sealed message","IR Cast text"};
constexpr const char* examples[] = {"Explain GPS in one sentence.", "How does ESP-NOW work?",
    "Give me a short packing list.", "Write a two-line poem."};
constexpr const char* tour[] = {
    "Start in Auto. T changes the view. P opens My contact. Hold Tab anywhere for help.",
    "P then Q for phones or Z for Zero. N reads alerts. P then L toggles live checks. W connects.",
    "M opens sealed messages. Public text options are 2 ESP-NOW, 5 Earshot and I IR Cast.",
    "3 opens Verifyum. Press V on a message for proof options. G0 (Home) then Y exits. N stays."
};
bool inboxJob(Job j) { return j==Job::Open || j==Job::Read || j==Job::Send; }
bool castJob(Job j) { return j==Job::CastText || j==Job::CastContact; }
bool soundJob(Job j) { return j==Job::Listen || j==Job::Play || j==Job::PlayContact || j==Job::HearContact; }
bool net(Job j) { return j == Job::Ask || j == Job::Board || j == Job::Check || j == Job::Saved || j == Job::Anchor || inboxJob(j); }
// SetWiFi reads a single pair. Never replace another network silently.
bool saveNetwork(const char* name, const char* password) {
    nvs_handle_t n;
    if (!*name || nvs_open("cardputer",NVS_READWRITE,&n)!=ESP_OK) return false;
    char prior[33]={};
    size_t bytes=sizeof(prior);
    const auto status=nvs_get_str(n,"wifi_ssid",prior,&bytes);
    const bool empty=status==ESP_ERR_NVS_NOT_FOUND || (status==ESP_OK && !prior[0]);
    // Publish a new name last. For an existing name only the password changes.
    bool ok=(empty || (status==ESP_OK && !strcmp(prior,name))) &&
        nvs_set_str(n,"wifi_password",password)==ESP_OK;
    if (ok && empty && nvs_set_str(n,"wifi_ssid",name)!=ESP_OK) {
        nvs_erase_key(n,"wifi_password");
        nvs_commit(n);
        ok=false;
    }
    ok=ok && nvs_commit(n)==ESP_OK;
    char check[65]={};
    bytes=sizeof(check);
    ok=ok && nvs_get_str(n,"wifi_password",check,&bytes)==ESP_OK && !strcmp(check,password);
    sodium_memzero(check,sizeof(check));
    bytes=sizeof(prior);
    ok=ok && nvs_get_str(n,"wifi_ssid",prior,&bytes)==ESP_OK && !strcmp(prior,name);
    nvs_close(n);
    return ok;
}
unsigned pref(const char* key, unsigned fallback, bool write = false) {
    nvs_handle_t n;
    if (nvs_open("aamio_ui",write ? NVS_READWRITE : NVS_READONLY,&n) != ESP_OK) return fallback;
    uint8_t v = fallback;
    if (write) {
        if (nvs_set_u8(n,key,v) == ESP_OK) nvs_commit(n);
    } else if (nvs_get_u8(n,key,&v) != ESP_OK) v = fallback;
    nvs_close(n);
    return v;
}
bool storeFlag(const char* name,bool enabled) {
    nvs_handle_t n;
    if (nvs_open("aamio_ui",NVS_READWRITE,&n)!=ESP_OK) return false;
    bool ok=nvs_set_u8(n,name,enabled?1:0)==ESP_OK && nvs_commit(n)==ESP_OK;
    nvs_close(n);
    return ok && pref(name,2)==unsigned(enabled);
}

bool nextKey(int k) { return k == KEY_SLASH || k == KEY_DOT; }
bool prevKey(int k) { return k == KEY_COMMA || k == KEY_SEMICOLON; }
unsigned moveIndex(unsigned current, unsigned count, int key) {
    if (!count) return 0;
    return (current + count + (nextKey(key) ? 1 : prevKey(key) ? -1 : 0)) % count;
}
const char* initial(Field f) { return f == Field::Local ? "Hello from my ADV!" : ""; }
unsigned limit(Field field) {
    switch (field) {
        case Field::QR: return 78;
        case Field::Contact: return 64;
        case Field::Id: return 64;
        case Field::Audio: case Field::Cast: return 128;
        case Field::SSID: return 32;
        case Field::Password: return 63;
        case Field::Board: return 42;
        case Field::Local: return 44;
        default: return 200;
    }
}
template<size_t N> void copy(char (&dst)[N], const char* value) { strlcpy(dst,value,N); }
}  // namespace

struct AppAamio::Panel {
    View page = View::Menu, back = View::Menu, beforeQr = View::Menu;
    BtPage btPage = BtPage::Options;
    char btPeer[44]{};
    Field field = Field::Ask;
    Confirm action = Confirm::Ask;
    Job job = Job::None, pending = Job::None;
    adv::Result result;
    adv::Access access;
    unsigned tool = 0, selected = 0, band = 0, delayIndex = 0, offset = 0, wizard = 0;
    unsigned total = 0, stored = 0, tip = 0;
    uint32_t touched = 0, tabAt = 0, refresh = 0;
    int cursorX = 0, cursorY = 0;
    bool previewPoke = false, previewMail = false, previewExpired = false;
    bool inboxOpen=false, inboxExpired=false;
    uint32_t exitAt=0;
    unsigned mailScroll=0, mailLimit=0;
    adv::inbox::Invite previewItem{};
    bool canPreview() const {
        return !locked && (page==View::Menu || page==View::Inbox || page==View::Pokes ||
               (page==View::Edit && field!=Field::Password && field!=Field::SSID));
    }
    void clearPreview() {
        previewExpired=previewPoke=previewMail=false;
        sodium_memzero(&previewItem,sizeof previewItem);
    }
    bool cursorLit = false, exitPrompt = false;
    bool help = false, tab = false, asleep = false, radio = false, gps = false;
    bool saveOnJoin = false, otherNetwork = false;
    bool autoWifi = true, pauseWifi = false;
    bool custom=false, listening=false, sounds=true, pairWaiting=false;
    unsigned newMail=0, newPokes=0;
    uint32_t pollDelay=0, directAt=0, directLife=0;
    enum class Share { Plain, Direct, Poke, Zero } share=Share::Plain;
    bool pokeQr() const { return share==Share::Poke || share==Share::Zero; }
    uint32_t qrSession=0, viewAt=0, peerUntil=0;
    unsigned inviteIndex=0;
    // RAM only. Each draft belongs to one exact write address and full key.
    struct Draft { char route[65], text[201]; uint32_t until; };
    static constexpr unsigned draftLimit=3;
    Draft drafts[draftLimit]={};
    unsigned composing=draftLimit;
    bool proofView = false, textView = false, card = false;
    bool proofExcerpt = false, radioHistory = false;
    unsigned qrIndex = 0, qrOffset = 0, historyIndex = 0;
    uint32_t positionAt = 0;
    char checking[27] = {};
    char draft[201] = {}, wifi[65] = {}, ssid[33] = {}, qr[79] = {}, proof[1537] = {};
    adv::inbox::Invite invite{};
    adv::Result pollResult{};
    adv::Access pollAccess{};
    uint32_t lastPoll=0;
    bool polling=false, polled=false, pollOK=false, readingPair=false;
    bool locked=true, pin=false, off=false, storageFault=false;
    bool reopen=false, replaced=false;
    LockOp lockOp=LockOp::Entry;
    char currentPass[64]={};
    char pass[64]={}, repeat[64]={}, code[7]={}, bookKey[44]={};
    char peer[65] = {};
    char received[201] = {}, location[32] = {}, message[65] = {}, heading[26] = {};
    struct Entry { char source[16]; unsigned len; bool excerpt; } history[5] = {};
    char recent[2048] = {};
    unsigned entries = 0;
    uint32_t now() const { return GetHAL().millis(); }
    char* input() { return field == Field::Password || field == Field::SSID ? wifi : draft; }
    const char* subject() const { return draft[0] ? draft : initial(field); }
    void remember(const char* source, const char* value, bool excerpt=false) {
        if (!value || !*value || strlen(value) > 1536) return;
        const unsigned size=strlen(value)+1;
        unsigned kept=0,bytes=0;
        while (kept<entries && kept<4 && size+bytes+history[kept].len<=sizeof(recent)) {
            bytes+=history[kept++].len;
        }
        memmove(recent+size,recent,bytes);
        memcpy(recent,value,size);
        sodium_memzero(recent+size+bytes,sizeof(recent)-size-bytes);
        memmove(history+1,history,4*sizeof(Entry));
        entries=kept+1;
        copy(history[0].source,source);
        history[0].len=size;
        history[0].excerpt=excerpt;
    }
    const char* historyText(unsigned index) const {
        unsigned at=0;
        for (unsigned j=0;j<index && j<entries;++j) at+=history[j].len;
        return index<entries ? recent+at : "";
    }
    void set(View v, unsigned at = 0) {
        if (page==View::Bt && v!=View::Bt) stopBt();
        clearPreview();
        page=v;
        selected=at;
        offset=0;
        message[0]=0;
        help=false;
        touched=now();
    }
    void switchView() {
        if (storeFlag("view_v1",!custom)) {
            custom=!custom;
            if (!custom && page==View::Inbox && (selected==3 || selected==6 || selected==7)) selected=0;
            copy(message,custom?"Custom  T for Auto":"Auto  T for Custom");
        } else {
            if (page==View::QR) retreat();
            copy(message,"View not saved. Check NVS");
        }
    }
    unsigned findDraft(const char* route) const {
        for (unsigned i=0;i<draftLimit;i++)
            if (drafts[i].route[0] && !strcmp(route,drafts[i].route)) return i;
        return draftLimit;
    }
    void saveEdit() {
        if (composing==draftLimit) return;
        auto& d=drafts[composing];
        if (*draft) {
            copy(d.text,draft); copy(d.route,peer); d.until=peerUntil;
        } else sodium_memzero(&d,sizeof d);
        composing=draftLimit;
    }
    bool usablePeer() const {
        const auto utc=std::time(nullptr);
        return !peerUntil || (utc>=1704067200 && utc<peerUntil && peerUntil-utc<=720);
    }
    void writePeer() {
        if (!usablePeer()) { copy(message,"Expired. Get a new card"); return; }
        unsigned slot=findDraft(peer);
        if (slot==draftLimit) {
            for (unsigned i=0;i<draftLimit;i++) if (!drafts[i].route[0]) { slot=i; break; }
        }
        if (slot==draftLimit) { copy(message,"3 drafts full. N then D"); return; }
        composing=slot;
        edit(Field::Sealed);
        copy(draft,drafts[slot].text);
    }
    void home() {
        saveEdit();
        clearSecrets();
        lastJob=Job::None;
        if (radio) adv::radio::stop();
        radio = false;
        pending=Job::None;
        readingPair=false;
        saveOnJoin=false;
        sodium_memzero(wifi,sizeof(wifi));
        sodium_memzero(draft,sizeof(draft));
        sodium_memzero(proof,sizeof(proof));
        location[0]=received[0]=0;
        sodium_memzero(qr,sizeof qr);
        qrSession=0; share=Share::Plain;
        textView=proofView=proofExcerpt=radioHistory=false;
        checking[0]=0;
        set(View::Menu);
    }
    void edit(Field f, bool reset = true) {
        field=f;
        if (reset) sodium_memzero(input(), f == Field::Password || f == Field::SSID ? sizeof(wifi) : sizeof(draft));
        set(View::Edit);
    }
    void review(Confirm c) { action=c; set(View::Review); }
    void output(const char* title, View returnTo, bool text = false, bool showId = false) {
        copy(heading,title);
        back=returnTo;
        textView=text;
        proofView=showId;
        set(View::Output);
    }
    void notice(const char* title, const char* value, View returnTo) {
        lastJob=Job::None;
        copy(result.text,value);
        result.ok=false;
        output(title,returnTo);
    }
    void openQr() {
        beforeQr=page;
        qrIndex=selected;
        qrOffset=offset;
        set(View::QR);
    }
    void invalidShare(const char* reason) {
        deferredKey=KEY_NONE;
        if (page==View::QR) set(beforeQr,qrIndex);
        else if (page==View::MyAddress) set(View::Inbox);
        else if (page==View::Review && action==Confirm::CastContact) set(View::Cast,1);
        else set(View::Inbox);
        sodium_memzero(qr,sizeof qr);
        qrSession=0; share=Share::Plain;
        copy(message,reason);
    }
    bool liveShare() const {
        char current[79]={};
        if (pokeQr()) return adv::device::link(current) && !strcmp(qr,current);
        return share!=Share::Direct ||
            (adv::online() && qrSession && qrSession==adv::inbox::generation() &&
             adv::inbox::secondsLeft() && adv::inbox::contact(current) && !strcmp(qr,current));
    }
    void showQr(const char* value, bool isProof, Share kind=Share::Plain) {
        if (page==View::QR) set(beforeQr,qrIndex);
        if (!value || !*value || strnlen(value,79)>78) {
            sodium_memzero(qr,sizeof qr); share=Share::Plain;
            copy(message,"QR needs 1 to 78 bytes"); return;
        }
        copy(qr,value);
        proofView=isProof;
        share=kind;
        qrSession=kind==Share::Direct ? adv::inbox::generation() : 0;
        openQr();
        if (!liveShare()) invalidShare("Unavailable. Check Wi-Fi & time");
    }
    void wifiMenu(Job resume) {
        pending=resume;
        auto name=GetHAL().getSettings().GetString("wifi_ssid","");
        copy(ssid,name.c_str());
        set(View::Wifi,ssid[0] ? 0 : 1);
    }
    void wifiSetup() {
        wifiMenu(Job::None);
        // Only an explicit Wi-Fi choice starts a scan. Back and recovery
        // always return to the chooser, where a hidden SSID can be typed.
        if (!ssid[0] && !adv::online()) launch(Job::Scan);
    }
    void wifiRetry(const char* hint) {
        sodium_memzero(wifi,sizeof wifi);
        saveOnJoin=false;
        wifiMenu(pending);
        selected=1;
        copy(message,hint);
    }
    void openPanel() {
        custom=pref("view_v1",0)==1;
        autoWifi=pref("autowifi",1)!=0;
        // Saved Wi-Fi can help an explicit request, never activation or viewing.
        const auto state=adv::device::storage(&pin,&off);
        storageFault=state==adv::device::Storage::Error;
        if (off) {
            if (adv::device::openOff(false)) { entered(); return; }
            storageFault=true;
        }
        beginLock(state==adv::device::Storage::Empty?LockOp::Create:LockOp::Entry);
    }
    void joinSaved() {
        if (!ssid[0]) { copy(message,"Scan or enter a network"); return; }
        auto pass=GetHAL().getSettings().GetString("wifi_password","");
        launch(Job::JoinSaved,ssid,pass.c_str());
        sodium_memzero(pass.data(),pass.size());
    }
    void launch(Job kind, const char* data="", const char* password="", bool allowJoin=true) {
        if (net(kind) && !adv::online()) {
            wifiMenu(kind);
            if (allowJoin && autoWifi && !pauseWifi && ssid[0]) joinSaved();
            return;
        }
        if (radio) { adv::radio::stop(); radio=false; }
        const bool sound=soundJob(kind);
        if (sound) audio::set_keyboard_sfx_enable(false);
        const unsigned mode=kind==Job::Send?peerUntil:kind==Job::Read?unsigned(readingPair):
            kind==Job::Poll?0u:band;
        if (!adv::begin(kind,data,password,mode)) {
            if (sound) audio::set_keyboard_sfx_enable(true);
            if (castJob(kind)) {
                lastJob=kind;
                result.ok=false;
                copy(result.text,"Not enough memory. Nothing was sent. R reviews before retrying.");
                output("IR Cast",View::Cast);
                return;
            }
            if (kind==Job::JoinSaved || kind==Job::Connect || kind==Job::Scan) {
                wifiRetry("Low memory. Enter to retry");
                return;
            }
            notice("Low memory","Close other apps and retry. Nothing was sent.",kind==Job::Send?View::Edit:View::Menu);
            return;
        }
        job=kind;
        set(View::Working);
    }
    void proofFor(const char* value) {
        lastJob=Job::None;
        if (radio) { adv::radio::stop(); radio=false; }
        radioHistory=false;
        if (value!=proof) { proofExcerpt=value==result.text && result.textChanged; copy(proof,value); }
        if (adv::lastProofMatches(proof)) launch(Job::Saved);
        else review(adv::hasDraft(proof) ? Confirm::Anchor : Confirm::Draft);
    }
    void pick(unsigned which) {
        home();
        tool=which;
        switch (which) {
            case 0: edit(Field::Ask); break;
            case 1:
                if ((radio=adv::radio::start())) { gps=adv::gps::available(); set(View::Radio); }
                else notice("ESP-NOW","Radio unavailable. Close other radio apps and try again.",View::Menu);
                break;
            case 2: set(View::Verify); break;
            case 3: edit(Field::QR); break;
            case 4: set(View::Sound); break;
            case 5: edit(Field::Board); break;
            case 6: set(View::Guide); break;
            case 7: edit(Field::Local); break;
            case 8: card=false; set(View::History); break;
            case 9: wifiSetup(); break;
            case 10: set(View::Options); break;
            case 11: set(View::Inbox); break;
            case 12: set(View::Cast); break;
            case 13: btOptions(); break;
        }
    }
    void reviewMyContact() {
        if (!adv::inbox::contact(qr)) {
            pick(11);
            copy(message,"Open inbox, then I for IR Cast");
            return;
        }
        share=Share::Direct;
        qrSession=adv::inbox::generation();
        review(Confirm::CastContact);
    }
    void clearSecrets() {
        sodium_memzero(currentPass,sizeof currentPass);
        sodium_memzero(pass,sizeof pass);
        sodium_memzero(repeat,sizeof repeat);
        sodium_memzero(code,sizeof code);
    }
    void entered() {
        clearSecrets();
        locked=false;
        polled=pollOK=false;
        sounds=pref("sound_v1",1)!=0;
        const unsigned live=pref("live_v1",2);
        listening=live==1;
        if (live>1) { set(View::LiveIntro); return; }
        set(pref("tour",0)?View::Menu:View::Tour);
    }
    void setLive(bool on) {
        const bool stored=storeFlag("live_v1",on);
        listening=on;
        polled=pollOK=false;
        if (page==View::LiveIntro) set(pref("tour",0)?View::Menu:View::Tour);
        copy(message,!stored?"Session only. Not saved":
            on?(adv::online()?"Live checks on":"W  Connect Wi-Fi for alerts"):"Live checks off");
    }
    void toggleSounds() {
        sounds=!sounds;
        const bool stored=storeFlag("sound_v1",sounds);
        copy(message,!stored?"Session only. Not saved":sounds?"Alert sounds on":"Alert sounds muted");
    }
    // Only the idle UI reads the inbox. A poll can be active for several
    // seconds, so the saver draws from these counts instead of the worker.
    bool checkLease() {
        if (locked || polling || adv::busy()) return false;
        const bool open=adv::inbox::generation()!=0;
        const bool ended=inboxOpen && !open;
        inboxOpen=open;
        if (open) inboxExpired=previewExpired=false;
        if (ended) {
            inboxExpired=true;
            tip=~0u;
            if (canSound()) adv::alertTone(adv::Alert::Expiry);
        }
        return ended;
    }
    void refreshAlerts() {
        if (locked || polling || adv::busy()) return;
        checkLease();
        newPokes=adv::inbox::invitations();
        newMail=adv::inbox::unread();
        pairWaiting=adv::inbox::pairPending();
    }
    bool haveAlerts() const { return inboxExpired || newPokes || newMail || pairWaiting; }
    void alertLabel(char* buf,size_t cap) const {
        if (inboxExpired) snprintf(buf,cap,"Inbox expired");
        else if (newMail && newPokes) snprintf(buf,cap,"%u msg / %u poke%s",newMail,newPokes,newPokes==1?"":"s");
        else if (newMail) snprintf(buf,cap,"%u new message%s",newMail,newMail==1?"":"s");
        else if (newPokes) snprintf(buf,cap,"%u new poke%s",newPokes,newPokes==1?"":"s");
        else snprintf(buf,cap,"PC pairing update");
    }
    bool canSound() const {
        if (!sounds || locked || protectedPage()) return false;
        // The saver hides the entire conversation. While awake, leave the
        // reader, typing and other interactive views quiet.
        if (asleep) return true;
        return !previewPoke && !previewMail && !previewExpired && !help && !tab &&
            (page==View::Menu || page==View::Options || page==View::Guide || page==View::Verify);
    }
    bool readQueued() {
        if (!adv::inbox::unread()) return false;
        if (!adv::inbox::readAlert(pollResult)) {
            copy(message,"Cannot open message. Retry"); return true;
        }
        remember(pollResult.textChanged?"Excerpt":"Inbox",pollResult.text,pollResult.textChanged);
        if (page==View::Edit) {
            // Reading an alert must not replace the selected peer or edit buffer.
            previewMail=true;
            mailScroll=mailLimit=0;
        } else {
            result=pollResult;
            lastJob=Job::Read;
            output(*result.detail?result.detail:"New message",View::Inbox,true);
        }
        sodium_memzero(&pollResult,sizeof pollResult);
        return true;
    }
    void openAlert() {
        if (inboxExpired) { previewExpired=true; return; }
        if (page==View::Pokes && adv::inbox::pending(previewItem)) { previewPoke=true; return; }
        if (readQueued()) return;
        if (adv::inbox::pending(previewItem)) { previewPoke=true; return; }
        if (adv::inbox::pairPending()) {
            if (page==View::Edit) copy(message,"Finish draft. P then PC pairing");
            else { clearSecrets(); set(View::Pair); }
            return;
        }
        copy(message,"No new alerts");
    }
    void pokes() {
        clearSecrets();
        if (adv::device::unlocked() && !locked) set(View::Pokes);
        else reopen=true;
    }
    bool protectedPage() const {
        return page==View::Pass || page==View::Reset || page==View::ResetAgain || page==View::NoLock;
    }
    bool needCurrent() const {
        return (lockOp==LockOp::Pin || lockOp==LockOp::Strong || lockOp==LockOp::Off) && !off && !*currentPass;
    }
    bool digitsOnly() const {
        return needCurrent() || lockOp==LockOp::Entry ? pin : lockOp!=LockOp::Strong;
    }
    unsigned retryIn() const {
        if (!failures) return 0;
        const uint32_t delay=failures>=5?30000u:1000u<<failures;
        const uint32_t elapsed=now()-failedAt;
        return elapsed<delay?(delay-elapsed+999)/1000:0;
    }
    void beginLock(LockOp op) {
        clearSecrets(); lockOp=op;
        set(op==LockOp::Off && !needCurrent()?View::NoLock:View::Pass);
    }
    void cancelLock() {
        clearSecrets();
        if (locked) beginLock(lockOp==LockOp::Create?LockOp::Create:LockOp::Entry);
        else set(View::Security);
    }
    void runLock(Job kind,const char* next) {
        if (kind==Job::ReplaceIdentity) { listening=inboxOpen=inboxExpired=false; adv::inbox::close(); }
        const bool ok=adv::begin(kind,kind==Job::ChangeLock?currentPass:"",next,
                                 kind==Job::ReplaceIdentity && storageFault ? 1u : 0u);
        clearSecrets();
        if (!ok) {
            if (kind==Job::ReplaceIdentity) { reopen=true; return; }
            cancelLock(); copy(message,"Low memory. No change"); return;
        }
        job=kind;
        set(View::Working);
    }
    void lockResult(Job done) {
        clearSecrets();
        if (result.ok) failures=0;
        else {
            if (failures<5) ++failures;
            failedAt=now();
        }
        if (done==Job::ReplaceIdentity) {
            replaced=result.ok;
            reopen=true; // wipe the previous identity's complete UI state
            return;
        }
        if (!result.ok) {
            if (!locked && !adv::device::unlocked()) { reopen=true; return; }
            if (locked) {
                adv::device::lock();
                const auto state=adv::device::storage(&pin,&off);
                if (off) { reopen=true; return; }
                storageFault=state==adv::device::Storage::Error;
                beginLock(state==adv::device::Storage::Empty?LockOp::Create:LockOp::Entry);
            } else set(View::Security);
            copy(message,"Check code and stored setting"); return;
        }
        pin=lockOp==LockOp::Pin || done==Job::Create || (done==Job::Unlock && pin);
        off=done==Job::NoLock || done==Job::DisableLock;
        if (locked) entered();
        else set(View::Security);
        if (page!=View::LiveIntro) copy(message,off?"Lock OFF. Anyone has access":pin?"PIN on":"Strong phrase on");
    }
    void passKey(int key,const char* name,bool ctrl) {
        const size_t n=strlen(pass);
        if (storageFault && lockOp!=LockOp::Reset) {
            if (!ctrl && key==KEY_R) { clearSecrets(); openPanel(); }
            else if (ctrl && key==KEY_R && adv::device::damaged()) { clearSecrets(); set(View::Reset); }
            return;
        }
        if (ctrl && key==KEY_B) { cancelLock(); return; }
        if (ctrl && key==KEY_R && lockOp==LockOp::Entry) { clearSecrets(); set(View::Reset); return; }
        if (retryIn()) return;
        if (ctrl && locked && lockOp==LockOp::Entry && !pin && (key==KEY_L || key==KEY_O)) {
            beginLock(key==KEY_L?LockOp::Pin:LockOp::Off);
            return;
        }
        if (ctrl) return;
        if (lockOp==LockOp::Create && !n && !*repeat && key==KEY_O) { set(View::NoLock); return; }
        if (key==KEY_BACKSPACE) { if (n) pass[n-1]=0; else cancelLock(); return; }
        const bool numeric=digitsOnly();
        if (key==KEY_ENTER) {
            if (numeric?n!=4:n<16 || strspn(pass," ")==n) {
                copy(message,numeric?"Enter exactly four digits":"Use 16-63 printable characters"); return;
            }
            if (lockOp==LockOp::Entry) { runLock(Job::Unlock,pass); return; }
            if (needCurrent()) {
                copy(currentPass,pass);
                sodium_memzero(pass,sizeof pass);
                if (lockOp==LockOp::Off) set(View::NoLock);
                return;
            }
            if (!*repeat) {
                copy(repeat,pass); sodium_memzero(pass,sizeof pass); return;
            }
            if (sodium_memcmp(repeat,pass,sizeof pass)) {
                sodium_memzero(pass,sizeof pass); sodium_memzero(repeat,sizeof repeat);
                copy(message,"Mismatch. Enter new code again"); return;
            }
            runLock(lockOp==LockOp::Create?Job::Create:lockOp==LockOp::Reset?Job::ReplaceIdentity:
                    off?Job::EnableLock:Job::ChangeLock,pass);
            return;
        }
        if (!name || !*name || name[1]) return;
        if (numeric?(*name<'0' || *name>'9'):(*name<' ' || *name>'~')) {
            copy(message,numeric?"Digits only":"Printable ASCII only"); return;
        }
        if (n>=(numeric?4u:63u)) {
            sodium_memzero(pass,sizeof pass); copy(message,"Too long. Retype this entry"); return;
        }
        pass[n]=*name; pass[n+1]=0;
    }
    bool step(const char* state) const { return !strcmp(adv::inbox::pairing(),state); }
    void showPoke(bool forZero) {
        char url[79]={};
        if (adv::device::link(url)) showQr(url,false,forZero ? Share::Zero : Share::Poke);
        else copy(message,"Unlock to show your QR");
    }
    void pokeChoice() {
        switch (selected) {
            case 0:
                inviteIndex=0;
                if (adv::inbox::pending(invite)) set(View::Invite);
                else copy(message,"No open invitations");
                break;
            case 1: showPoke(false); break;
            case 2: clearSecrets(); set(View::Pair); break;
            case 3: set(View::Book); break;
            case 4: set(View::DeviceKey); break;
            case 5:
                if (adv::online()) launch(Job::Poll);
                else copy(message,"Offline. W from main menu");
                break;
            case 6: set(View::Inbox); break;
            case 7: setLive(!listening); break;
        }
    }
    void pairingKey(int k,const char* name) {
        if (k==KEY_N && (step("asked") || step("joined") || step("code"))) {
            clearSecrets(); launch(Job::Pair,"no"); return;
        }
        if (step("asked") && k==KEY_Y) { launch(Job::Pair,"join"); return; }
        if (step("code")) {
            const auto n=strlen(code);
            if (k==KEY_ENTER && n==6) { launch(Job::Pair,"yes",code); clearSecrets(); }
            else if (n<6 && name && *name>='0' && *name<='9' && !name[1]) code[n]=*name;
        } else if (step("agreed") && k==KEY_ENTER) launch(Job::Pair,"save");
        else if (k==KEY_ENTER && (step("waiting") || step("joined") || step("wait_yes"))) {
            readingPair=true;
            launch(Job::Read);
            if (pending!=Job::Read && (page!=View::Working || job!=Job::Read)) readingPair=false;
        }
    }
    void finishJob() {
        if (!adv::complete(result,access)) return;
        const auto done=job;
        job=Job::None;
        lastJob=done;
        if (soundJob(done)) audio::set_keyboard_sfx_enable(true);
        const bool stopped=adv::cancelled();
        if (authJob(done)) { lockResult(done); return; }
        if (done==Job::Poll) {
            polled=true; lastPoll=now(); pollOK=result.ok;
            pollDelay=pollOK?3000:12000;
            if (pollOK) adv::inbox::takePoll();
            pokes();
            copy(message,pollOK?"Checked for pokes":"Check Wi-Fi and clock");
            return;
        }
        if (done==Job::Pair || done==Job::Hello || (done==Job::Read && readingPair)) {
            readingPair=false;
            if (!result.text[0]) copy(result.text,result.detail[0]?result.detail:"Check Wi-Fi and try again.");
            output(result.detail[0]?result.detail:"Pokes",done==Job::Hello || step("idle") || step("over") ?
                   View::Pokes : View::Pair);
            return;
        }
        if (castJob(done)) {
            if (stopped && !result.ok)
                copy(result.text,"Stopped. Check the other screen before trying again.");
            if (result.ok)
                copy(result.text,custom?"One-way IR. Check the receiving device. Delivery is not confirmed.":
                    "Sent. Check the receiving device.");
            else if (!result.text[0]) copy(result.text,"Aim at the receiver and retry.");
            output(result.detail[0] && (custom || !result.ok)?result.detail:"IR Cast",View::Cast);
            return;
        }
        const char* joined=nullptr;
        const bool connecting=done==Job::Connect || done==Job::JoinSaved;
        if (connecting && result.ok && !adv::online()) {
            result.ok=false;
            copy(result.detail,"Wi-Fi dropped");
            copy(result.text,"Choose a network to reconnect.");
        }
        if (connecting && !stopped && result.ok) pauseWifi=false;
        if (done==Job::Connect) {
            if (saveOnJoin && !stopped && result.ok && adv::online())
                joined=saveNetwork(ssid,wifi) ? "Wi-Fi saved" : "Save failed. Try SetWiFi";
            saveOnJoin=false;
            sodium_memzero(wifi,sizeof(wifi));
        }
        if ((connecting || done==Job::Scan) && (stopped || !result.ok)) {
            pauseWifi=true;
            wifiRetry(stopped?"Stopped. Choose a network":done==Job::Scan?"Scan failed. Enter to retry":
                adv::online()?"Clock not set. Check internet":done==Job::Connect?
                "Check password. Enter to retry":"Offline. Enter finds networks");
            return;
        }
        if (stopped && done==Job::Check) { edit(Field::Id,false); return; }
        if (stopped && done==Job::Saved) { set(View::Verify,2); return; }
        // If a submission returned an ID, a late stop must never hide it.
        if (stopped && done==Job::Anchor && !result.proofId[0]) {
            notice("Verifyum",adv::draftUncertain()?"No confirmation. Resume with the same text to check the submission.":"Stopped. Draft kept.",View::Verify);
            return;
        }
        if (stopped && done!=Job::Anchor && !(result.ok && (done==Job::Read || done==Job::Send || done==Job::Ask))) {
            if (done==Job::Play) { edit(Field::Audio,false); return; }
            if (done==Job::Ask || done==Job::Send) {
                notice("Stopped","It may have arrived. Check before trying again.",View::Edit);
            } else home();
            return;
        }
        if (done==Job::Scan) {
            if (!access.count) wifiRetry("No networks. Enter to retry");
            else set(View::Networks);
            return;
        }
        if (connecting && result.ok && pending!=Job::None) {
            Job resume=pending;
            pending=Job::None;
            field=resume==Job::Ask ? Field::Ask : resume==Job::Board ? Field::Board : Field::Id;
            if (resume==Job::Ask) review(Confirm::Ask);
            else if (resume==Job::Anchor) review(Confirm::Anchor);
            else if (resume==Job::Send) { field=Field::Sealed; review(Confirm::Send); }
            else if (resume==Job::Open) review(Confirm::Open);
            else if (resume==Job::Check) {
                if (checking[0]) launch(resume,checking,"",false);
                else edit(Field::Id,false);
            } else launch(resume,draft,"",false);
            if (joined) copy(message,joined);
            return;
        }
        if (connecting) {
            home();
            polled=false;
            copy(message,joined ? joined : "Wi-Fi connected");
            return;
        }
        if (!result.text[0]) copy(result.text,result.detail);
        if (inboxJob(done) || done==Job::PlayContact || done==Job::HearContact) {
            if (result.ok && done==Job::HearContact && adv::inbox::valid(result.text)) {
                if (!result.cardUntil) { notice("Invalid contact","Missing signed expiry.",View::Inbox); return; }
                peerUntil=result.cardUntil;
                copy(peer,result.text);
                review(Confirm::Peer);
                return;
            }
            if (done==Job::Open && result.ok) {
                char contact[65]={};
                set(View::Inbox);
                if (adv::inbox::contact(contact)) { showQr(contact,false,Share::Direct); return; }
            }
            if (done==Job::Read && result.ok) remember(result.textChanged?"Excerpt":"Inbox",result.text,result.textChanged);
            if (done==Job::Send && result.ok) {
                remember("Sent",draft);
                sodium_memzero(draft,sizeof draft);
                saveEdit();
            }
            output(result.detail[0]?result.detail:"Messages",done==Job::Send && !result.ok ? View::Edit : View::Inbox,
                result.ok && done==Job::Read);
            return;
        }
        if (done==Job::Ask && result.ok) { remember("Question",draft); remember(result.textChanged?"Excerpt":"AI reply",result.text,result.textChanged); }
        if (done==Job::Listen && result.ok) remember("Heard",result.text);
        if (done==Job::Play && result.ok) remember("Played",draft);
        if (done==Job::Local && result.ok) remember("Local",subject());
        if (done==Job::Check || done==Job::Saved || done==Job::Anchor) {
            qr[0]=0;
            if (result.proofId[0]) adv::proofUrl(result.proofId,qr);
            output("Verifyum",View::Verify,false,qr[0]);
        } else {
            bool sound=done==Job::Play || done==Job::Listen || done==Job::Silent;
            output(result.detail[0]?result.detail:guide[tool].name,sound && !(done==Job::Play && !result.ok) ? View::Sound : View::Edit,
                   result.ok && (done==Job::Ask || done==Job::Listen));
        }
    }

    void submit() {
        switch (field) {
            case Field::Contact:
                if (adv::inbox::valid(draft)) { peerUntil=0; copy(peer,draft); review(Confirm::Peer); }
                else copy(message,"Address, space, then full key");
                break;
            case Field::Sealed:
                if (draft[0] && adv::inbox::valid(peer)) review(Confirm::Send);
                else copy(message,"Type a message first");
                break;
            case Field::Ask: if (*draft) review(Confirm::Ask); else set(View::Templates); break;
            case Field::Radio: if (*draft) review(Confirm::Broadcast); else set(View::Radio); break;
            case Field::Board: launch(Job::Board,draft); break;
            case Field::Audio: if (*draft) review(Confirm::Play); else copy(message,"Type a message first"); break;
            case Field::Cast:
                if (draft[strspn(draft," ")]) review(Confirm::CastText);
                else copy(message,"Type a public message first");
                break;
            case Field::QR: showQr(draft,false); break;
            case Field::Local: launch(Job::Local,subject()); break;
            case Field::Proof: if (*draft) proofFor(draft); else copy(message,"Enter the exact message"); break;
            case Field::Id: {
                checking[0]=0;
                if (!adv::proofId(draft,checking)) copy(message,"Use a proof ID or viewer URL");
                else launch(Job::Check,checking);
                break;
            }
            case Field::SSID:
                if (!wifi[0]) copy(message,"Type the network name");
                else { copy(ssid,wifi); edit(Field::Password); }
                break;
            case Field::Password:
                if (wifi[0] && strlen(wifi)<8) copy(message,"Use 8+ characters or blank");
                else {
                    const auto saved=GetHAL().getSettings().GetString("wifi_ssid","");
                    otherNetwork=!saved.empty() && saved!=ssid;
                    set(View::Remember);
                }
                break;
        }
    }
    void accept() {
        lastJob=Job::None;
        switch (action) {
            case Confirm::Open: launch(Job::Open); break;
            case Confirm::Peer: writePeer(); break;
            case Confirm::Send:
                if (!usablePeer()) copy(message,"Expired. N then Ctrl+B to keep");
                else launch(Job::Send,draft,peer);
                break;
            case Confirm::PlayContact: launch(Job::PlayContact); break;
            case Confirm::HearContact: launch(Job::HearContact); break;
            case Confirm::Ask: launch(Job::Ask,draft); break;
            case Confirm::Play: launch(Job::Play,draft,""); break;
            case Confirm::CastText: launch(Job::CastText,draft); break;
            case Confirm::CastContact: {
                char current[65]={};
                if (!liveShare() || !adv::inbox::contact(current) || strcmp(qr,current)) {
                    set(View::Cast,1);
                    copy(message,"Contact changed. Check again");
                } else launch(Job::CastContact);
                break;
            }
            case Confirm::Listen: launch(Job::Listen); break;
            case Confirm::Location:
            case Confirm::Broadcast: {
                bool fix=action==Confirm::Location;
                if (fix && (now()-positionAt>=5000 || !adv::gps::available())) {
                    location[0]=0;
                    gps=adv::gps::available();
                    set(View::Radio);
                    copy(message,gps?"Position expired. G to refresh":"Position unavailable. Not sent");
                    break;
                }
                const char* text=fix?location:draft;
                const bool queued=radio && adv::radio::send(text);
                if (queued && !fix) { remember("Sent to radio",text); draft[0]=0; }
                location[0]=0;
                set(View::Radio);
                copy(message,queued ? "Sent to radio. No receipt." : "Not sent. Check the channel.");
                break;
            }
            case Confirm::Draft:
                if (adv::saveDraft(proof,result)) {
                    review(Confirm::Anchor);
                } else output("Verifyum",View::Verify);
                break;
            case Confirm::Anchor: launch(Job::Anchor,proof); break;
            case Confirm::Remove: {
                bool ok=adv::discardDraft();
                set(View::Verify);
                copy(message,ok?"Draft deleted":"Keep draft. Check its status.");
                break;
            }
            case Confirm::Save: {
                bool ok=GetHAL().mountAamioCard() && adv::history::save(result.text);
                set(View::Output);
                copy(message,ok?"Saved to SD card":"Save failed. Check SD card.");
                break;
            }
        }
    }
    void stopBt() {
        adv::bt::stop();
        sodium_memzero(btPeer,sizeof btPeer);
    }
    void btOptions(bool find=false) {
        stopBt();
        btPage=BtPage::Options;
        set(View::Bt,find?1:0);
    }
    void startBt(bool find) {
        using adv::bt::Mode;
        uint8_t own[32]{};
        if (!adv::device::publicBytes(own)) {
            btOptions(find);
            copy(message,"Unlock your contact first");
            return;
        }
        selected=find?1:0;
        refresh=now();
        if (!adv::bt::start(find?Mode::Find:Mode::Share,own,refresh)) {
            btPage=BtPage::Problem;
            return;
        }
        btPage=find?BtPage::Finding:BtPage::Sharing;
        selected=0;
    }
    int btIndex() const {
        char key[44]; int power;
        for (unsigned i=0;i<adv::bt::count();++i)
            if (adv::bt::result(i,key,power) && !strcmp(key,btPeer)) return static_cast<int>(i);
        return -1;
    }
    void handleBt(int k) {
        if (k==KEY_N && btPage!=BtPage::Options) { retreat(); return; }
        switch (btPage) {
            case BtPage::Options:
                if (k==KEY_ENTER) {
                    if (selected) startBt(true);
                    else btPage=BtPage::Consent;
                } else selected=moveIndex(selected,2,k);
                break;
            case BtPage::Consent:
                if (k==KEY_Y) startBt(false);
                break;
            case BtPage::Sharing:
                if (k==KEY_ENTER && adv::bt::mode()==adv::bt::Mode::Off) btOptions();
                break;
            case BtPage::Finding: {
                const auto n=adv::bt::count();
                const int match=btIndex();
                if (prevKey(k) || nextKey(k)) {
                    selected=moveIndex(match<0?0:static_cast<unsigned>(match),n,k);
                    btPeer[0]=0;
                } else if (k==KEY_ENTER) {
                    // A new, stronger signal must never take the place of the selected key.
                    if (match>=0) {
                        adv::bt::stop();
                        btPage=BtPage::Review;
                    } else if (!n && adv::bt::mode()==adv::bt::Mode::Off) startBt(true);
                    else copy(message,"Choose a visible key first");
                }
                break;
            }
            case BtPage::Review:
                if (k==KEY_Y) {
                    const char* status=adv::device::known(btPeer)?"Already in Contacts":
                        adv::device::count()>=adv::device::maximum?"Full. Remove a contact first":
                        adv::device::add(btPeer)?"Contact saved":"Not saved. Check storage";
                    btOptions(true);
                    copy(message,status);
                }
                break;
            case BtPage::Problem:
                if (k==KEY_ENTER) retreat();
                break;
        }
    }
    static void keyRows(const char* pk) {
        // Keep all 43 characters in the same groups as Zero.
        char a[22];
        for (int i=0;i<3;++i) {
            const auto p=pk+16*i;
            if (i<2) snprintf(a,sizeof a,"%.4s %.4s %.4s %.4s",p,p+4,p+8,p+12);
            else snprintf(a,sizeof a,"%.4s %.4s %.3s",p,p+4,p+8);
            screen::row(i,a);
        }
    }
    void drawBt() {
        using namespace screen;
        char a[48], key[44]; int power;
        const bool active=adv::bt::mode()!=adv::bt::Mode::Off;
        snprintf(a,sizeof a,"%us",adv::bt::secondsLeft(now()));
        switch (btPage) {
            case BtPage::Options:
                start("BT Cast","J");
                row(0,"Share nearby",selected==0);
                row(1,"Find nearby",selected==1);
                row(2,selected?"Ask them to share":"Share my public key");
                row(3,selected?"their public key.":"for 60 seconds.");
                finish(*message?message:", /  Pick   Enter  Open   Del");
                break;
            case BtPage::Consent:
                start("Share nearby?","60s");
                row(0,"Anyone nearby can");
                row(1,"copy your public key.");
                row(2,"They can keep it.");
                row(3,"Del stops sharing.");
                finish("Y  Share     N  Cancel");
                break;
            case BtPage::Sharing:
                start(active?"Sharing key":"Sharing ended",active?a:"");
                keyRows(adv::device::key());
                small(7,78,"Compare all 11 groups.");
                finish(active?"Del  Stop sharing":"Enter or Del  Back");
                break;
            case BtPage::Finding: {
                start("Find nearby",active?a:"Done");
                const auto n=adv::bt::count();
                if (!n) {
                    btPeer[0]=0;
                    row(0,active?"Listening...":"No contacts found");
                    row(1,active?"On the other device":"Update both devices.");
                    row(2,active?"choose Share nearby":"Share nearby, then Y");
                    row(3,active?"and press Y.":"on the other device.");
                    finish(active?"Del  Stop":"Enter  Retry     Del  Back");
                    break;
                }
                int idx=btIndex();
                if (idx>=0) selected=static_cast<unsigned>(idx);
                else if (*btPeer || selected>=n) selected=0;
                const unsigned first=selected>=4?selected-3:0;
                for (unsigned i=first;i<n && i<first+4;++i) {
                    if (!adv::bt::result(i,key,power)) continue;
                    if (i==selected) copy(btPeer,key);
                    snprintf(a,sizeof a,"%.8s  %d dBm",key,power);
                    row(i-first,a,i==selected);
                }
                finish(*message?message:", /  Pick   Enter  Check   Del");
                break;
            }
            case BtPage::Review:
                start("Same key?");
                keyRows(btPeer);
                small(7,78,"Match all 11 groups first.");
                finish("Y  Match and save    N  Cancel");
                break;
            case BtPage::Problem:
                start("BT Cast stopped");
                lines(*adv::bt::error()?adv::bt::error():"Bluetooth unavailable. Restart ADV and retry.");
                finish("Enter  Back");
                break;
        }
    }
    void retreat() {
        if (page==View::Bt) {
            if (btPage==BtPage::Options) home();
            else btOptions(btPage==BtPage::Review || btPage==BtPage::Finding || selected==1);
            return;
        }
        if (page==View::Working) { adv::cancel(); return; }
        if (page==View::MyAddress || page==View::Drafts) {
            set(View::Inbox); return;
        }
        if (page==View::Pair || page==View::Invite || page==View::DeviceKey || page==View::Book) { pokes(); return; }
        if (page==View::Security) { set(View::Options); return; }
        if (page==View::RemoveKey) { set(View::Book,selected); return; }
        if (page==View::Remember) { edit(Field::Password,false); return; }
        if (page==View::Output) {
            if (back==View::Menu) home();
            else if (back==View::Cast) {
                set(View::Cast,lastJob==Job::CastContact?1:0);
                lastJob=Job::None;
                sodium_memzero(draft,sizeof(draft));
            }
            else if (back==View::Wifi) wifiMenu(pending);
            else if (back==View::History) set(back,historyIndex);
            else set(back);
        } else if (page==View::QR) {
            set(beforeQr,qrIndex);
            offset=qrOffset;
        } else if (page==View::History && radioHistory && radio) {
            radioHistory=false;
            set(View::Radio);
        } else if (page==View::Review) {
            switch(action) {
                case Confirm::Open: case Confirm::Peer: case Confirm::PlayContact: case Confirm::HearContact:
                    set(View::Inbox); break;
                case Confirm::Location: location[0]=0; set(View::Radio); break;
                case Confirm::Save: set(View::Output); break;
                case Confirm::Listen: set(View::Sound); break;
                case Confirm::CastContact: set(View::Cast,1); break;
                case Confirm::Draft: case Confirm::Anchor: set(View::Verify,1); break;
                case Confirm::Remove: set(View::Verify,4); break;
                default: set(View::Edit); break;
            }
        } else if (page==View::Networks || (page==View::Edit && (field==Field::SSID || field==Field::Password))) {
            sodium_memzero(wifi,sizeof(wifi));
            wifiMenu(pending);
        } else if (page==View::Wifi && pending!=Job::None) {
            const auto before=pending;
            pending=Job::None;
            if (before==Job::Read && readingPair) { readingPair=false; set(View::Pair); }
            else if (before==Job::Open || before==Job::Read) set(View::Inbox);
            else if (before==Job::Send) edit(Field::Sealed,false);
            else if (before==Job::Anchor || before==Job::Saved) set(View::Verify);
            else edit(before==Job::Ask?Field::Ask:before==Job::Board?Field::Board:Field::Id,false);
        } else if (page==View::Templates) set(View::Edit);
        else if (page==View::Edit && field==Field::Radio) set(View::Radio);
        else if (page==View::Edit && field==Field::Audio) set(View::Sound);
        else if (page==View::Edit && field==Field::Cast) {
            sodium_memzero(draft,sizeof(draft));
            set(View::Cast);
        }
        else if (page==View::Edit && (field==Field::Contact || field==Field::Sealed)) {
            saveEdit();
            sodium_memzero(draft,sizeof draft);
            set(View::Inbox);
        }
        else if (page==View::Edit && (field==Field::Proof || field==Field::Id)) set(View::Verify);
        else {
            if (page==View::Tour) pref("tour",1,true);
            home();
        }
    }
    void verifyChoice() {
        switch (selected) {
            case 0: edit(Field::Id); break;
            case 1:
                if (proof[0] && adv::hasDraft(proof)) proofFor(proof);
                else edit(Field::Proof);
                break;
            case 2:
                if (adv::lastProof(qr)) launch(Job::Saved);
                else copy(message,"No saved proof ID yet");
                break;
            case 3: {
                char id[27]={},url[49]={};
                if (adv::lastProof(id) && adv::proofUrl(id,url)) showQr(url,true);
                else copy(message,"No saved proof ID yet");
                break;
            }
            case 4:
                if (!adv::hasDraft()) copy(message,"No pending draft");
                else if (adv::draftUncertain()) copy(message,"Retry with original text");
                else review(Confirm::Remove);
                break;
        }
    }
    void inboxChoice() {
        if (selected==8) { pokes(); return; }
        if (selected==1 && readQueued()) return;
        char contact[65]={};
        const bool active=adv::inbox::contact(contact);
        if (selected==6) { band=(band+1)%3; return; }
        if (!active) {
            if (!selected) review(Confirm::Open);
            else { selected=0; copy(message,"Open inbox first. Enter"); }
            return;
        }
        switch(selected) {
            case 0: showQr(contact,false,Share::Direct); break;
            case 1: readingPair=false; launch(Job::Read); break;
            case 2:
                if (adv::inbox::sender(peer)) { peerUntil=0; review(Confirm::Peer); }
                else copy(message,"Read a signed message first");
                break;
            case 3: edit(Field::Contact); break;
            case 4:
                copy(qr,contact);
                share=Share::Direct;
                qrSession=adv::inbox::generation();
                review(Confirm::PlayContact); break;
            case 5: review(Confirm::HearContact); break;
            case 7:
                copy(qr,contact);
                share=Share::Direct;
                qrSession=adv::inbox::generation();
                set(View::MyAddress); break;
        }
    }
    void selectNetwork() {
        if (selected==0) {
            joinSaved();
        } else if (selected==1) launch(Job::Scan);
        else if (selected==2) edit(Field::SSID);
        else {
            if (adv::online()) { pauseWifi=true; GetHAL().wifiDisconnect(); wifiMenu(pending); }
            else copy(message,"Wi-Fi is already offline");
        }
    }
    void editKey(int key, const char* name, bool ctrl) {
        char* buf=input();
        unsigned len=strlen(buf);
        message[0]=0;
        if (ctrl) {
            if (key>=KEY_1 && key<KEY_1+6 && (field==Field::Ask || field==Field::Radio ||
                    field==Field::QR || field==Field::Sealed)) {
                const char* letters[]={"æ","ø","å","Æ","Ø","Å"};
                if (len+2<=limit(field)) memcpy(buf+len,letters[key-KEY_1],3);
                else copy(message,"Full. Use Del to edit");
            }
            else if (key==KEY_B) retreat();
            else if (field==Field::Sealed && key==KEY_T) switchView();
            else if (field==Field::Ask && key==KEY_T) set(View::Templates);
            else if ((field==Field::Local || field==Field::QR) && key==KEY_Q) showQr(subject(),false);
            else if (field==Field::Local && key==KEY_E) launch(Job::Silent);
        } else if (key==KEY_ENTER) submit();
        else if (key==KEY_BACKSPACE) {
            if (len) {
                do { --len; } while (len && (static_cast<unsigned char>(buf[len])&0xc0)==0x80);
                buf[len]=0;
            }
            else retreat();
        } else if (name && name[0]>=' ' && name[0]<='~' && !name[1]) {
            if (len==limit(field)) copy(message,"Full. Use Del to edit");
            else { buf[len]=name[0]; buf[len+1]=0; }
        }
    }
    void handle(int k, const char* name, bool ctrl) {
        message[0]=0;
        const bool enter=k==KEY_ENTER;
        const bool move=prevKey(k)||nextKey(k);
        if (page==View::Pass) { passKey(k,name,ctrl); return; }
        if (protectedPage()) {
            if (k==KEY_N || k==KEY_BACKSPACE || (ctrl && k==KEY_B)) cancelLock();
            else if (!ctrl && page==View::Reset && k==KEY_Y) set(View::ResetAgain);
            else if (!ctrl && page==View::ResetAgain && k==KEY_D) beginLock(LockOp::Reset);
            else if (!ctrl && page==View::NoLock && k==KEY_Y && !retryIn())
                runLock(lockOp==LockOp::Create?Job::NoLock:Job::DisableLock,currentPass);
            return;
        }
        if (page==View::Working && authJob(job)) return;
        if (locked) return;
        if (page==View::LiveIntro) {
            if (!ctrl && (enter || k==KEY_N)) setLive(enter);
            return;
        }
        if (previewExpired) {
            if (k==KEY_N || k==KEY_BACKSPACE || (ctrl && k==KEY_B) || (enter && !ctrl)) {
                inboxExpired=false;
                clearPreview();
                // A draft always returns to the same editor. Other screens
                // can lead to the usual explicit Open inbox confirmation.
                if (enter && page!=View::Edit) { tool=11; set(View::Inbox); review(Confirm::Open); }
            }
            return;
        }
        if (previewMail) {
            if (enter || k==KEY_BACKSPACE || k==KEY_N || (ctrl && k==KEY_B)) clearPreview();
            else if (prevKey(k) && mailScroll) --mailScroll;
            else if (nextKey(k) && mailScroll<mailLimit) ++mailScroll;
            return;
        }
        if (previewPoke) {
            if (k==KEY_BACKSPACE || k==KEY_N || (ctrl && k==KEY_B)) { clearPreview(); return; }
            if (!enter) return;
            if (page==View::Edit && field!=Field::Sealed && *input()) {
                copy(message,"Del back. Finish draft first");
                return;
            }
            // Recheck the exact post. New arrivals must never redirect Enter.
            const unsigned n=adv::inbox::invitations();
            for (unsigned j=0;j<n;j++) {
                adv::inbox::Invite current{};
                if (adv::inbox::invitation(j,current) && !strcmp(current.post,previewItem.post)
                    && !strcmp(current.from,previewItem.from)) {
                    if (page==View::Edit && field==Field::Sealed) {
                        saveEdit();
                        sodium_memzero(draft,sizeof draft);
                    }
                    invite=current; inviteIndex=j;
                    set(View::Invite);
                    return;
                }
            }
            clearPreview(); copy(message,"Invite expired. Check Pokes");
            return;
        }
        if (canPreview() && k==KEY_N && (ctrl || page!=View::Edit)) {
            openAlert();
            return;
        }
        if (page==View::Pair && k==KEY_BACKSPACE && *code) { code[strlen(code)-1]=0; return; }
        if (page==View::Edit) { editKey(k,name,ctrl); return; }
        if (k==KEY_BACKSPACE || (ctrl && k==KEY_B)) { retreat(); return; }
        if (page==View::Working) return;
        if (!ctrl && k==KEY_W && (page==View::Tour || page==View::Options)) {
            pick(9);
            return;
        }
        if (!ctrl && k==KEY_T && (page==View::Menu || page==View::Tour || page==View::Pokes ||
            page==View::Inbox || page==View::Sound || page==View::Options ||
            page==View::MyAddress || (page==View::QR && share!=Share::Zero) || page==View::Review)) {
            switchView(); return;
        }
        switch (page) {
            case View::Pass: break;
            case View::Bt: if (!ctrl) handleBt(k); break;
            case View::Pokes:
                if (!ctrl && k==KEY_W) pick(9);
                else if (enter) pokeChoice();
                else if (k==KEY_Q) { selected=1; pokeChoice(); }
                else if (!ctrl && k==zeroKey) { selected=1; showPoke(true); }
                else if (!ctrl && k==compareKey) set(View::DeviceKey);
                else if (k==KEY_L) { selected=7; pokeChoice(); selected=0; }
                else if (k==KEY_M) set(View::Inbox);
                else selected=moveIndex(selected,8,k);
                break;
            case View::Security:
                if (k==KEY_BACKSPACE) set(View::Options);
                else if (k==KEY_R || (enter && selected==3)) set(View::Reset);
                else if (retryIn()) copy(message,"Wait before trying again");
                else if (k==KEY_O || (enter && selected==2)) {
                    if (off) copy(message,"Lock already off");
                    else beginLock(LockOp::Off);
                } else if (enter) beginLock(selected?LockOp::Pin:LockOp::Strong);
                else selected=moveIndex(selected,4,k);
                break;
            case View::DeviceKey: if (enter) pokes(); break;
            case View::MyAddress: if (enter) set(View::Inbox); break;
            case View::Drafts: {
                auto& d=drafts[selected];
                if (k==KEY_D && *d.route) {
                    sodium_memzero(&d,sizeof d);
                    copy(message,"Draft deleted");
                } else if (enter && *d.route) {
                    copy(peer,d.route); peerUntil=d.until;
                    if (!adv::inbox::generation()) copy(message,"Del then open inbox first");
                    else if (!usablePeer()) copy(message,"Expired. Get a new card");
                    else review(Confirm::Peer);
                } else selected=moveIndex(selected,draftLimit,k);
                break;
            }
            case View::Invite:
                if (k==KEY_C) {
                    const auto n=adv::inbox::invitations();
                    inviteIndex=n?(inviteIndex+1)%n:0;
                    if (!adv::inbox::invitation(inviteIndex,invite)) pokes();
                    else offset=0;
                } else if (k==KEY_Y) launch(Job::Hello,invite.post);
                else if (k==KEY_N) { adv::inbox::dismiss(invite.post); pokes(); }
                else scroll(k);
                break;
            case View::Pair: pairingKey(k,name); break;
            case View::Book:
                if (k==KEY_R && adv::device::contact(selected,bookKey)) set(View::RemoveKey,selected);
                else selected=moveIndex(selected,adv::device::count(),k);
                break;
            case View::RemoveKey:
                if (k==KEY_Y) {
                    const bool ok=adv::device::remove(bookKey);
                    set(View::Book);
                    copy(message,ok?"Removed":"Check device storage");
                } else if (k==KEY_N) set(View::Book,selected);
                break;
            case View::Menu:
                if (k==pokeKey) pokes();
                else if (k>=KEY_1 && k<=KEY_9) pick(k-KEY_1);
                else if (k==KEY_W) pick(9);
                else if (k==KEY_V) pick(2);
                else if (k==KEY_S) pick(10);
                else if (k==KEY_M) pick(11);
                else if (k==KEY_I) pick(12);
                else if (!ctrl && k==btKey) pick(13);
                else if (enter) pick(tool);
                else tool=moveIndex(tool,tools,k);
                break;
            case View::Tour:
                if (enter && wizard==3) retreat();
                else if (enter || nextKey(k)) wizard=(wizard+1)%4;
                else if (prevKey(k)) wizard=(wizard+3)%4;
                break;
            case View::Guide:
                if (enter && selected!=6) pick(selected);
                else if (move) selected=moveIndex(selected,tools,k);
                break;
            case View::Templates:
                if (enter) { copy(draft,examples[selected]); set(View::Edit); }
                else selected=moveIndex(selected,4,k);
                break;
            case View::Review:
                if (action==Confirm::Ask ? enter : k==KEY_Y) accept();
                else if (k==KEY_N) retreat();
                else if (move) scroll(k);
                break;
            case View::QR:
                if (enter) retreat();
                else if (!ctrl && pokeQr()) {
                    if (!liveShare()) invalidShare("Contact changed or offline");
                    else if (k==zeroKey) share=share==Share::Zero ? Share::Poke : Share::Zero;
                    else if (k==compareKey) set(View::DeviceKey);
                }
                break;
            case View::Output:
                if (enter) retreat();
                else if (move) scroll(k);
                else if (k==KEY_V && textView) proofFor(result.text);
                else if (k==KEY_Q && proofView) openQr();
                else if (k==KEY_R && back==View::Cast) {
                    if (lastJob==Job::CastText) review(Confirm::CastText);
                    else if (lastJob==Job::CastContact) reviewMyContact();
                }
                else if (k==KEY_M && back==View::Cast && lastJob==Job::CastContact) pick(11);
                else if (k==KEY_R && proofView && result.proofPending) {
                    char saved[27]={};
                    if (lastJob!=Job::Check && adv::lastProof(saved) && !strcmp(saved,result.proofId))
                        launch(Job::Saved);
                    else { copy(checking,result.proofId); launch(Job::Check,checking); }
                }
                else if (k==KEY_S && textView && !(back==View::History && card)) review(Confirm::Save);
                else if (k==KEY_W && canRepairWifi()) wifiMenu(lastJob);
                break;
            case View::Inbox:
                if (k==pokeKey) pokes();
                else if (k==KEY_D) set(View::Drafts);
                else if (k==KEY_Q) { selected=0; inboxChoice(); }
                else if (k==KEY_I) { pick(12); selected=1; }
                else if (enter) inboxChoice();
                else if (move) {
                    // Auto keeps both card actions. Custom also exposes typing,
                    // manual band selection and address details in this menu.
                    do { selected=moveIndex(selected,9,k); }
                    while (!custom && (selected==3 || selected==6 || selected==7));
                }
                break;
            case View::Cast:
                if (k==KEY_M) pick(11);
                else if (enter && !selected) edit(Field::Cast);
                else if (enter) reviewMyContact();
                else selected=moveIndex(selected,2,k);
                break;
            case View::Remember:
                if (enter || k==KEY_N || (k==KEY_Y && !otherNetwork)) {
                    saveOnJoin=k==KEY_Y;
                    launch(Job::Connect,ssid,wifi);
                    if (!saveOnJoin || page!=View::Working) {
                        sodium_memzero(wifi,sizeof(wifi));
                        saveOnJoin=false;
                    }
                }
                break;
            case View::Wifi: {
                const unsigned first=ssid[0]?0:1;
                if (enter) selectNetwork();
                else selected=first+moveIndex(selected-first,4-first,k);
                break;
            }
            case View::Networks:
                if (enter && selected==access.count) edit(Field::SSID);
                else if (enter) { copy(ssid,access.names[selected]); edit(Field::Password); }
                else selected=moveIndex(selected,access.count+1,k);
                break;
            case View::Verify:
                if (enter) verifyChoice(); else selected=moveIndex(selected,5,k);
                break;
            case View::Radio:
                if (enter) edit(Field::Radio,false);
                else if (k==KEY_H) { card=false; radioHistory=true; set(View::History); }
                else if (k==KEY_G && gps && adv::gps::position(location,sizeof(location))) {
                    positionAt=now();
                    review(Confirm::Location);
                }
                else if (move) scroll(k);
                break;
            case View::Sound:
                if (!enter) selected=moveIndex(selected,4,k);
                else if (!selected) band=(band+1)%3;
                else if (selected==1) edit(Field::Audio);
                else if (selected==2) review(Confirm::Listen);
                else launch(Job::Silent);
                break;
            case View::History: {
                unsigned count=card?stored:entries;
                if (k==KEY_C) {
                    if (!card && !GetHAL().mountAamioCard()) { copy(message,"Insert a FAT SD card"); break; }
                    card=!card; selected=0; stored=card ? adv::history::count() : 0;
                } else if (count && enter) {
                    if (card && !adv::history::load(selected,result.text,sizeof(result.text))) {
                        copy(message,"Cannot read this entry");
                        break;
                    }
                    if (!card) copy(result.text,historyText(selected));
                    historyIndex=selected;
                    result.textChanged=!card && history[selected].excerpt;
                    result.ok=true;
                    output(card?"From SD card":history[selected].source,View::History,true);
                } else selected=moveIndex(selected,count,k);
                break;
            }
            case View::Options:
                if (k==KEY_L || (enter && selected==5)) set(View::Security);
                else if (k==KEY_A || (enter && selected==6)) { selected=6; setLive(!listening); }
                else if (k==KEY_M || (enter && selected==7)) { selected=7; toggleSounds(); }
                else if (k==KEY_O && !off) beginLock(LockOp::Off);
                else if (k==KEY_R) set(View::Reset);
                else if (enter && selected==0) {
                    const unsigned next=(delayIndex+1)%delayCount;
                    pref("idle",delays[next].code,true);
                    if (pref("idle",255)==delays[next].code) delayIndex=next;
                    else copy(message,"Could not save idle tips");
                }
                else if (enter && selected==1) { wizard=0; set(View::Tour); }
                else if (enter && selected==2) { set(View::Guide); }
                else if (enter && selected==3) {
                    snprintf(result.text,sizeof(result.text),"Free heap %u B\nLargest block %u B\nLowest free %u B",
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
                      (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_8BIT));
                    result.ok=true;
                    output("Memory",View::Options);
                } else if (enter && selected==4) {
                    pref("autowifi",!autoWifi,true);
                    bool saved=pref("autowifi",autoWifi)!=0;
                    if (saved==autoWifi) copy(message,"Could not save setting");
                    else { autoWifi=saved; pauseWifi=false; }
                } else selected=moveIndex(selected,8,k);
                break;
            default: break;
        }
    }
    Job lastJob=Job::None;
    bool canRepairWifi() const {
        return !result.ok && net(lastJob) && !proofView &&
            (back==View::Edit || back==View::Inbox || (back==View::Verify && !adv::online()));
    }
    void scroll(int k) {
        if (prevKey(k) && offset>0) --offset;
        else if (nextKey(k) && offset<total) ++offset;
    }

    bool showingCard() const {
        return page==View::QR || page==View::MyAddress ||
            (page==View::Review && (action==Confirm::PlayContact || action==Confirm::CastContact));
    }
    bool comparingKey() const {
        return page==View::DeviceKey || page==View::Invite ||
            (page==View::Review && action==Confirm::Peer && usablePeer()) ||
            (page==View::Bt && (btPage==BtPage::Sharing || btPage==BtPage::Review));
    }
    // Only an editable field registers a cell. The cell is always on plain ink.
    void cursorAt(unsigned column,unsigned line) {
        cursorX=7+8*column;
        cursorY=25+17*line;
        cursorLit=((now()-touched)/500)%2==0;
        if (cursorLit) GetHAL().canvas.fillRect(cursorX,cursorY,6,12,screen::mint);
    }
    void draw() {
        using namespace screen;
        cursorX=0;
        refreshAlerts();
        if (showingCard() && !liveShare()) invalidShare("Contact changed or offline");
        auto end=[this](const char* hint) {
            if (haveAlerts() && !locked && !protectedPage() && !previewExpired && !previewPoke && !previewMail) {
                GetHAL().canvas.fillCircle(11,10,6,0xFFB64D);
                if (!*message && canPreview()) {
                    char label[40]={},status[52]={};
                    alertLabel(label,sizeof label);
                    snprintf(status,sizeof status,"%s  %s",page==View::Edit?"Ctrl+N":"N",label);
                    finish(status);
                    return;
                }
            }
            finish(*message ? message : hint);
        };
        char a[80]={}, b[72]={};
        auto list=[this](const char* const* items, unsigned count) {
            const auto start=selected>=4?selected-3:0;
            for (unsigned j=start; j<count && j<start+4; ++j) screen::row(j-start,items[j],selected==j);
        };
        auto block=[this](const char* value, int first=0) {
            unsigned available=4-first;
            int n=screen::lines(value,0,0,0,false);
            total=n>(int)available?n-available:0;
            if (offset>total) offset=total;
            screen::lines(value,offset,available,first);
        };
        if (previewExpired && !help) {
            start("Inbox expired");
            row(0,"New messages stopped.");
            row(1,"Open an inbox to get");
            row(2,"messages again.");
            if (page==View::Edit) row(3,"Use M from main menu.");
            end(page==View::Edit?"Del  Resume typing":"Enter  Open inbox?   Del  Later");
            return;
        }
        if (previewMail && !help) {
            const char* body=historyText(0);
            const int count=screen::lines(body,0,0,0,false);
            mailLimit=count>4?unsigned(count-4):0;
            snprintf(a,sizeof a,"%u/%u",mailScroll+1,mailLimit+1);
            start(history[0].excerpt?"New excerpt":"New message",a);
            screen::lines(body,mailScroll,4,0);
            end(", / Read     Del  Resume typing");
            return;
        }
        if (previewPoke && !help) {
            start("New invitation",previewItem.prefix);
            row(0,"Check key before reply");
            lines(previewItem.message[0]?previewItem.message:"Wants to connect",0,3,1);
            end("Enter  Open    Del  Go back");
            return;
        }
        if (help) {
            bool proofHelp=page==View::Verify || (page==View::QR && proofView) ||
                (page==View::Output && back==View::Verify) ||
                (page==View::Working && (job==Job::Check || job==Job::Saved || job==Job::Anchor)) ||
                (page==View::Review && (action==Confirm::Draft || action==Confirm::Anchor || action==Confirm::Remove));
            start(proofHelp?"Verifyum":page==View::QR && pokeQr()?"Poke QR":guide[tool].name,"HELP");
            if (previewExpired) lines("From the main menu press M. Choose Open inbox. Press Y to confirm.");
            else if (previewMail) lines("Read with , and /. Del returns to your draft. Open History to read this message again.");
            else if (previewPoke) lines("Enter shows the full key. Del goes back to your work. No reply is sent.");
            else if (page==View::LiveIntro) lines("Only while online and unlocked. Pokes use your public key tag. Exiting stops checks.");
            else if (page==View::Options) lines("A toggles live checks. M mutes alerts. Chat is quiet until the screen saver starts.");
            else if (page==View::Pass && storageFault && lockOp!=LockOp::Reset)
                lines("R retries without changes. Back up before reset. Reset replaces your key and contacts.");
            else if (protectedPage()) lines("PIN is a convenience lock. Strong uses 16-63 printable characters. Off gives anyone access.");
            else if (page==View::Wifi || page==View::Networks)
                lines("Choose a 2.4 GHz network. If yours is hidden, select Enter network name. Del goes back.");
            else if (page==View::Remember) lines("Enter connects once. Y saves after joining. Use SetWiFi to replace a different network.");
            else if (page==View::Edit && field==Field::Password) lines("Type the password. Enter opens save options. Ctrl+B goes back. Tab returns here.");
            else if (page==View::Edit && (field==Field::Ask || field==Field::Radio || field==Field::Sealed || field==Field::QR))
                lines("Ctrl+1..6 types æ ø å Æ Ø Å. Limits in bytes. Ctrl+B goes back. Enter continues.");
            else if (page==View::Pokes) lines("W Wi-Fi. Q phone. Z Zero. K full key. L toggles live checks. N reads new alerts.");
            else if (page==View::DeviceKey) lines("Compare all groups on both screens. If any differ, cancel the invitation.");
            else if (page==View::Invite) lines("Y opens an inbox if needed and sends a sealed hello. Compare the full key. C next. N skips.");
            else if (page==View::Menu) lines("N reads alerts. Ctrl+N while typing. S adjusts sounds. T Auto / Custom. P contact. J BT Cast.");
            else if (page==View::Bt) lines("Share on one, Find on the other. Sharing stops after 60s. The key stays for comparison.");
            else if (page==View::Inbox) lines("N reads alerts. D shows drafts. Choose Open inbox to resume. P then L for checks.");
            else if (page==View::QR && share==Share::Direct) lines("This QR shares a write address and full key. No signed expiry. Ask for a fresh contact later.");
            else if (page==View::QR && share==Share::Zero)
                lines("On Zero press 0, P, then Enter. K here shows the key. Z for phone QR. Del goes back.");
            else if (page==View::QR && share==Share::Poke)
                lines("Public link for phones. Z for Zero. K shows the key. Press L in Pokes to listen.");
            else if (page==View::Pair) lines("Use the six digits on your PC and ADV screens. Never take the code from a message.");
            else if (page==View::Edit && field==Field::Cast) lines("Use up to 128 printable ASCII characters. Enter reviews public text. Ctrl+B discards it.");
            else if (page==View::Review && (action==Confirm::CastText || action==Confirm::CastContact))
                lines("Aim at the IR receiver. Y sends once. N goes back. Check the receiving device.");
            else if (page==View::Working && castJob(job))
                lines("Keep the devices facing each other. Del stops IR. Check the other screen before retrying.");
            else if (page==View::Output && back==View::Cast)
                lines("Check the other screen. R reviews the same item. Only Y sends again. Enter goes back.");
            else if (page==View::Edit) lines("Fn + / types a ?. Del erases. Ctrl+B goes back. Enter continues.");
            else if (page==View::Review && action==Confirm::Anchor) lines("Your message stays here. Publication permanently records its salted fingerprint on Solana.");
            else if (page==View::Review && action==Confirm::Draft) lines("Save a fingerprint on this ADV. Keep the original text to resume. Nothing is sent.");
            else if (page==View::QR && proofView) lines("Anyone can open this public proof. Compare the ID with the one you expect.");
            else if (proofHelp && page==View::Output && result.proofPending) lines("R checks this ID again. Q opens its public QR. Neither key creates a new proof.");
            else if (proofHelp) lines(guide[2].help);
            else if (page==View::Working && job==Job::JoinSaved)
                lines("Saved Wi-Fi tries twice. Del skips it. Press W in the menu to choose another network.");
            else if (page==View::Working) lines("Del asks to stop. A request may already have reached the service.");
            else lines(guide[tool].help);
            finish("Tab  Return     G0 (Home)  Exit?");
            return;
        }
        switch(page) {
            case View::LiveIntro:
                start("Live alerts","WI-FI");
                row(0,"Check pokes online and");
                row(1,"messages in open inbox.");
                row(2,"Chat sounds only with");
                row(3,"screen saver. S options.");
                end("Enter  On (default)    N  Off");
                break;
            case View::Pass: {
                const bool numeric=digitsOnly();
                if (storageFault && lockOp!=LockOp::Reset) {
                    start("Storage error");
                    const bool broken=adv::device::damaged();
                    row(0,broken?"Damaged profile":"Cannot read profile");
                    row(1,"No changes made.");
                    row(2,"Back up before reset.");
                    row(3,broken?"Reset loses contacts.":"Retry or restart ADV.");
                    end(broken?"R Retry  Ctrl+R Reset  G0 Exit?":"R Retry       G0 Exit?"); break;
                }
                const bool entry=lockOp==LockOp::Entry;
                const bool old=needCurrent();
                snprintf(a,sizeof a,"%u/%u",unsigned(strlen(pass)),numeric?4u:63u);
                start(old?(numeric?"Current PIN":"Current phrase"):entry?(numeric?"Unlock PIN":"Unlock phrase"):
                    *repeat?(numeric?"Repeat PIN":"Repeat phrase"):numeric?"New PIN":"New strong phrase",a);
                if (retryIn()) {
                    snprintf(a,sizeof a,"Retry in %u s",retryIn());
                    row(0,"Check code or storage"); row(1,a);
                } else if (entry && !numeric) {
                    row(0,"Ctrl+L  Switch to PIN"); row(1,"Ctrl+O  Switch to Off"); row(2,"Ctrl+R  Lost phrase");
                } else if (entry) {
                    row(0,"Enter four digits"); row(1,"Ctrl+R  Lost PIN");
                } else if (old) {
                    row(0,lockOp==LockOp::Off?"Turn lock off":lockOp==LockOp::Pin?"Switch to PIN":"Use strong phrase");
                    row(1,"Current code required");
                } else if (numeric) {
                    row(0,"Four digits, easy lock");
                    row(1,lockOp==LockOp::Reset?"Replaces key & contacts":"Weak on copied flash");
                    if (lockOp==LockOp::Create && !*repeat && !*pass) row(2,"O  No lock instead");
                } else {
                    row(0,"Use 16-63 random chars");
                    row(1,"No password recovery");
                }
                const auto count=strlen(pass)>23 ? 23u : unsigned(strlen(pass));
                memset(a,'*',count); a[count]=0;
                row(3,a);
                if (!retryIn()) cursorAt(count,3);
                end(entry?"Enter Unlock   G0 Exit?":"Enter Next   Ctrl+B Back"); break;
            }
            case View::Security:
                start("Lock & reset",off?"OFF":pin?"PIN":"STRONG");
                row(0,"Strong phrase",selected==0);
                row(1,"4-digit PIN",selected==1);
                row(2,"O  Turn lock off",selected==2);
                row(3,"R  Reset identity",selected==3);
                end("Enter Select   , /   Del Back"); break;
            case View::NoLock:
                start("No lock?", "WARNING");
                row(0,"Anyone with the device");
                row(1,"can use the key and");
                row(2,"read your contacts.");
                row(3,"Stored without a lock.");
                end("Y Turn off     N Cancel"); break;
            case View::Reset:
                start("Reset identity?", "WARNING");
                row(0,"Lose key and contacts.");
                row(1,"Old link stops working.");
                row(2,"Wi-Fi settings stay.");
                row(3,"Set a new PIN next.");
                end("Y Continue     N Keep"); break;
            case View::ResetAgain:
                start("Last warning");
                lines("D then confirm a new PIN to replace this identity. Pair again with everyone.");
                end("D Replace     N Cancel"); break;
            case View::Pokes: {
                const unsigned count=adv::inbox::invitations();
                const char* status=!adv::online()?"OFFLINE":polling?"CHECK":!listening?"PAUSED":
                    !polled?"START":pollOK?"ON":"RETRY";
                start(custom?"Pokes / Custom":"Pokes / Auto",status);
                snprintf(a,sizeof a,"Review new poke (%u)",count);
                const char* items[]={count?a:"Invitations",
                    custom?"Q  My poke QR":"Q  Ask to connect","Pair with PC","Saved contacts","My full key",
                    "Check pokes once","M  Messages",listening?"L  Live checks: On":"L  Live checks: Off"};
                list(items,8);
                end(!adv::online()?"W  Connect Wi-Fi     Z  Zero QR":
                    listening?"Z Zero QR   K Key   L Stop live":"Z Zero QR  K Key  L Start live");
                break;
            }
            case View::Invite: {
                const auto n=adv::inbox::invitations(invite.from);
                snprintf(a,sizeof a,"%u/%u %.8s",n,adv::inbox::invitations(),invite.prefix);
                start(adv::device::known(invite.from)?"Saved key":"Unknown key",a);
                char body[240]={};
                snprintf(body,sizeof body,"%s\n%s",invite.from,invite.message);
                block(body);
                end("Y Hello  N Skip  C Next  ,/ Read"); break;
            }
            case View::MyAddress: {
                snprintf(a,sizeof a,"%us",adv::inbox::secondsLeft());
                start("Write directly",a);
                snprintf(a,sizeof a,"%.20s",qr); row(0,a); row(1,qr+21); row(2,qr+45);
                row(3,"No signed expiry");
                end("Del Back   T View"); break;
            }
            case View::Drafts: {
                const auto& d=drafts[selected];
                snprintf(a,sizeof a,"%u/%u",selected+1,draftLimit);
                start("Local drafts",a);
                if (*d.route) {
                    row(0,d.route+21); row(1,d.route+45);
                    row(2,d.text); row(3,"Exit clears all drafts");
                    end(", / Move   Enter Review   D Del");
                } else { row(0,"Empty slot"); end(", / Browse     Del Back"); }
                break;
            }
            case View::Bt: drawBt(); break;
            case View::DeviceKey: {
                start("My public key",adv::device::tag());
                const char* pk=adv::device::key();
                if (adv::device::unlocked() && strlen(pk)==43) {
                    keyRows(pk);
                    small(7,78,"Compare all 11 groups.");
                } else row(0,"Unlock to see the key.");
                end("Del  Back"); break;
            }
            case View::RemoveKey:
                start("Remove contact?"); lines(bookKey); end("Y  Remove      N  Keep"); break;
            case View::Book: {
                const auto n=adv::device::count();
                snprintf(a,sizeof a,"%u/%u",n?selected+1:0,n);
                start("Contacts",a);
                if (adv::device::contact(selected,bookKey)) {
                    lines(bookKey); end(", / Browse    R Remove    Del");
                } else { lines("Pair with a PC to save its full key."); end("Del  Back"); }
                break;
            }
            case View::Pair: {
                start("PC pairing",adv::inbox::pairing());
                if (step("idle") || step("over")) {
                    lines("Send a poke from the PC. Answer it here. Start poke pair on PC.");
                    end("Del  Back");
                } else if (step("code")) {
                    snprintf(a,sizeof a,"ADV code  %s",adv::inbox::digits()); row(0,a);
                    row(1,"Check against PC screen");
                    snprintf(a,sizeof a,"PC code   %s",code); row(2,a);
                    cursorAt(10+strlen(code),2);
                    row(3,"Confirm on both devices");
                    end("Enter  Match & send   N Refuse");
                } else {
                    lines(adv::inbox::pairingPeer(),0,2);
                    row(2,step("asked")?"Accept pairing request?":step("agreed")?"Retry saving key?":"Check for next message");
                    end(step("asked")?"Y  Join       N  Refuse":step("agreed")?"Enter Save     Del Back":
                        step("joined")?"Enter Check     N Refuse":"Enter Check     Del Back");
                }
                break;
            }
            case View::Menu: {
                snprintf(a,sizeof(a),"%u/%u",tool+1,tools);
                start(custom?"aamio / Custom":"aamio / Auto",a);
                if (custom) {
                    for (int i=0;i<4;++i) {
                        unsigned j=(tool+tools+i-1)%tools;
                        snprintf(a,sizeof(a)," %c   %s",guide[j].tip[0],guide[j].name);
                        row(i,a,i==1);
                    }
                } else {
                    row(0,"P  My contact / Pokes");
                    row(1,"M  Sealed messages");
                    snprintf(a,sizeof a," %c   %s",guide[tool].tip[0],guide[tool].name);
                    row(2,a,true);
                    row(3,adv::online()?"W  Wi-Fi connected":"W  Connect Wi-Fi");
                }
                end(listening && !adv::online()?"W  Connect Wi-Fi for alerts":
                    "P Pokes   T View   , /   Enter");
                break;
            }
            case View::Guide: {
                snprintf(a,sizeof(a),"%u/%u",selected+1,tools);
                start(guide[selected].name,a);
                lines(guide[selected].help);
                end(", /  Browse   Enter  Open   Del");
                break;
            }
            case View::Tour:
                snprintf(a,sizeof(a),"%u/4",wizard+1);
                start(custom?"Quick tour Custom":"Quick tour Auto",a);
                lines(tour[wizard]);
                end(wizard==3?"Enter  Start":"Enter  Next          Del  Skip");
                break;
            case View::Templates:
                start("Ask ideas","EDITABLE");
                list(examples,4);
                end(", /  Move   Enter  Use     Del");
                break;
            case View::Edit: {
                char* buf=input();
                int length=strlen(buf);
                snprintf(a,sizeof(a),"%d/%u",length,limit(field));
                start(fields[(unsigned)field],a);
                if (!length) {
                    cursorAt(0,0);
                    if (field==Field::Local) { row(1,initial(field)); row(3,"Type to replace sample"); }
                    else if (field==Field::Ask) { row(1,"Type your question"); row(3,"Ctrl+T  Try an idea"); }
                    else if (field==Field::Board) { row(1,"Word or #tag"); row(3,"Blank shows all"); }
                    else if (field==Field::Password) { row(1,ssid); row(3,"Blank if open network"); }
                    else if (field==Field::Radio) { row(1,"Nearby public message"); row(3,"Enter to review"); }
                    else if (field==Field::Cast) { row(1,"Public infrared text"); row(3,"No private details"); }
                    else if (field==Field::Id) { row(1,"ID or viewer URL"); row(3,"Enter to check online"); }
                    else if (field==Field::Proof) lines("Type exact text. Reuse it to open a saved draft.",0,3,1);
                    else if (field==Field::Contact) lines("Type the address, a space and the full key. Or use Hear contact.",0,3,1);
                    else if (field==Field::Sealed) { row(1,"Sealed to"); row(2,peer+21); row(3,peer+45); }
                    else if (field==Field::SSID) row(1,"Enter network name");
                    else row(1,"Type a message");
                } else {
                    int cells=0; unsigned char bytes[202]={};
                    for (int j=0;j<length;++j)
                        if ((static_cast<unsigned char>(buf[j])&0xc0)!=0x80) bytes[cells++]=j;
                    bytes[cells]=length;
                    int start=cells>91 ? (cells/23-3)*23 : 0;
                    for (int i=0;i<4 && start+i*23<=cells;++i) {
                        int base=start+i*23;
                        int stop=cells-base>23?base+23:cells;
                        int n=bytes[stop]-bytes[base];
                        if (field==Field::Password) memset(a,'*',n);
                        else memcpy(a,buf+bytes[base],n);
                        a[n]=0;
                        row(i,a);
                    }
                    cursorAt(cells%23,(cells-start)/23);
                }
                end(field==Field::Sealed? (custom?"Enter Review  Ctrl+T Auto":"Enter Review  Ctrl+B Keep"):
                    field==Field::Password?"Enter  Next      Ctrl+B  Back":
                    field==Field::Local?"Enter  Test   Ctrl+Q  QR   Tab":
                    field==Field::Ask || field==Field::Cast?"Enter  Review   Ctrl+B  Back":
                    "Enter  Next     Ctrl+B  Back");
                break;
            }
            case View::Review: {
                if (action==Confirm::Peer && peerUntil && usablePeer())
                    snprintf(a,sizeof a,"CZ01 %lds",long(peerUntil-std::time(nullptr)));
                start(action==Confirm::Location?"Public location":action==Confirm::Anchor?"Verifyum":"Review",
                      action==Confirm::Ask?"ASK AI":action==Confirm::Peer?
                      (peerUntil?(*a?a:"EXPIRED"):"NO SIGNED TTL"):"CONFIRM");
                switch(action) {
                    case Confirm::Open: lines(adv::device::unlocked()?"Open a temporary inbox with your saved device key? Exiting ends access.":"Open a temporary inbox? P sets up a permanent key and ends this session."); break;
                    case Confirm::Peer:
                        row(0,"Compare all 43 key chars");
                        row(1,peer+21); row(2,peer+45);
                        snprintf(a,sizeof(a),"To: %.20s",peer); row(3,a); break;
                    case Confirm::Send:
                        snprintf(a,sizeof(a),"To: %.20s",peer);
                        row(0,a); block(draft,1); break;
                    case Confirm::PlayContact: lines("Play your public contact for nearby devices? Remove headphones first."); break;
                    case Confirm::HearContact: lines("Listen for a signed contact for 30 seconds? Compare keys after."); break;
                    case Confirm::Ask:
                        row(0,"Public contact request.");
                        row(1,"Bot owner sees question.");
                        block(draft,2);
                        break;
                    case Confirm::Broadcast: row(0,"Public on this channel"); block(draft,1); break;
                    case Confirm::Location: row(0,"Broadcast once?"); block(location,1); break;
                    case Confirm::Play: row(0,"Public audio. No headset"); block(draft,1); break;
                    case Confirm::CastText: row(0,"Public IR text"); block(draft,1); break;
                    case Confirm::CastContact:
                        row(0,"Share my public contact?");
                        snprintf(a,sizeof(a),"%.20s",qr);
                        row(1,a); row(2,qr+21); row(3,qr+45);
                        break;
                    case Confirm::Listen: lines("Turn on the microphone for up to 30 seconds? No recording is saved."); break;
                    case Confirm::Draft:
                        row(0,proofExcerpt?"Save draft of excerpt?":"Save private draft here?");
                        row(1,"Keep the original text.");
                        block(proof,2);
                        break;
                    case Confirm::Anchor:
                        row(0,"Permanent public proof.");
                        row(1,proofExcerpt?"Excerpt fingerprint.":adv::draftUncertain()?"Retry same submission.":"Only fingerprint sent.");
                        block(proof,2);
                        break;
                    case Confirm::Remove: lines("Delete your local draft? You cannot recover its private salt."); break;
                    case Confirm::Save: lines(result.textChanged?"Save only this excerpt as plain text on SD?":"Save as plain text on SD? Only the newest 8 entries are kept."); break;
                }
                end(action==Confirm::Ask?"Enter Send  , / Read  Del Back":
                    action==Confirm::CastText?"Y Cast   , / Read    N Edit":
                    action==Confirm::CastContact?"Y  Cast via IR       N  Cancel":
                    action==Confirm::Peer?"Y  Keys match      N  Cancel":
                    action==Confirm::Anchor?"Y Publish  , / Read   N Cancel":
                    "Y Yes    N No      , / Scroll");
                break;
            }
            case View::Working:
                start(job==Job::JoinSaved?"Saved Wi-Fi":guide[tool].name,"BUSY");
                adv::status(a,sizeof(a));
                lines(!custom && castJob(job)?"Keep aiming at the receiving device.":a,0,2);
                GetHAL().canvas.fillRoundRect(8,72,188,5,2,0x21364F);
                GetHAL().canvas.fillRoundRect(8+(now()/16)%153,72,35,5,2,mint);
                finish(job==Job::JoinSaved?"Del  Skip    Hold Tab for help":"Del  Stop    Hold Tab for help");
                break;
            case View::Output:
                snprintf(a,sizeof(a),"%u/%u",offset+1,total+1);
                start(heading, textView && result.textChanged?"EXCERPT":result.ok ? (total?a:"") : "INFO");
                block(result.text);
                end(back==View::Cast && lastJob==Job::CastContact?"R Review   M Messages   Del":
                    back==View::Cast?"R Review again   Enter Back":
                    proofView && result.proofPending?"R Check  Q QR   , / Read   Del":
                    proofView?"Q  Viewer QR   , / Read    Del":
                    textView && back==View::History && card?"V Proof      , / Read      Del":
                    textView?"V Proof   S Save  , / Read  Del":
                    canRepairWifi()?
                    "W Wi-Fi   , / Read   Del Back":", /  Read       Enter  Back");
                break;
            case View::Remember:
                start("Wi-Fi","");
                if (otherNetwork) {
                    row(0,"Connect once?");
                    row(1,"Another network is");
                    row(2,"saved. Change it in");
                    row(3,"SetWiFi.");
                } else {
                    row(0,"Remember this network?");
                    row(1,"Y saves the name and");
                    row(2,"password in SetWiFi");
                    row(3,"after you connect.");
                }
                end(otherNetwork?"Enter  Once         Del  Back":"Enter  Once   Y  Save   Del Back");
                break;
            case View::Wifi: {
                start("Wi-Fi",adv::online()?"ONLINE":pending!=Job::None?"DRAFT KEPT":"OFFLINE");
                snprintf(a,sizeof(a),"Saved: %s",ssid);
                const char* items[]={a,"Find networks","Enter network name","Disconnect"};
                const unsigned first=ssid[0]?0:1;
                for (unsigned i=first;i<4;++i) row(i-first,items[i],selected==i);
                if (first) small(7,78,"Use a 2.4 GHz network.");
                end(", /  Move    Enter  Use    Del");
                break;
            }
            case View::Networks: {
                start("Choose Wi-Fi","2.4 GHz");
                const char* items[8]={};
                for (unsigned i=0;i<access.count;++i) items[i]=access.names[i];
                items[access.count]="Enter network name";
                list(items,access.count+1);
                end("Enter  Select         Del  Back");
                break;
            }
            case View::Radio:
                snprintf(a,sizeof(a),"CH %d",adv::radio::channel());
                start("ESP-NOW",a);
                row(0,"Public broadcast");
                block(*received?received:"Waiting for nearby text. Use the same channel.",1);
                end(gps?"Enter Write   G GPS  H History":"Enter Write  H History  Del Back");
                break;
            case View::Inbox: {
                char contact[65]={};
                bool active=adv::inbox::contact(contact);
                if (active) snprintf(a,sizeof a,"%us",adv::inbox::secondsLeft());
                start(custom?"Messages Custom":"Messages Auto",!adv::online()?"OFFLINE":active?a:"SEALED");
                snprintf(a,sizeof(a),"Band: %s",bands[band]);
                const char* items[]={active?(custom?"My contact QR":"Q  Write directly"):"Open inbox",newMail?"Read next message":"Check inbox","Reply to sender",
                      "Type contact","Play my contact","Hear contact",a,"Compare my key","P  Pokes & pairing"};
                if (custom) list(items,9);
                else {
                    constexpr unsigned order[]={0,1,2,4,5,8};
                    unsigned current=0;
                    while (current<5 && order[current]!=selected) ++current;
                    const unsigned first=current>3?current-3:0;
                    for (unsigned n=first;n<6 && n<first+4;++n)
                        row(n-first,items[order[n]],current==n);
                }
                end(active?"D Drafts  T View  I IR  , / Move":"Enter Open  P Pokes  T View");
                break;
            }
            case View::Cast: {
                start("IR Cast","PUBLIC");
                row(0,"Write text",selected==0);
                row(1,"My public contact",selected==1);
                row(2,"Start IR receive first.");
                row(3,"Aim at the receiver.");
                end(", / Move   Enter   M Messages");
                break;
            }
            case View::Sound: {
                start(custom?"Earshot Custom":"Earshot Auto","PUBLIC");
                snprintf(a,sizeof(a),"Band: %s",bands[band]);
                const char* items[]={a,"Play text","Listen for text","Silent test (High)"};
                list(items,4);
                end(", / Move   Enter Use   T View");
                break;
            }
            case View::Verify: {
                start("Verifyum",adv::hasDraft()?"DRAFT":"");
                const char* items[]={"Check ID or URL",proof[0] && adv::hasDraft(proof)?"Resume saved draft":"Prove or resume text",
                    "Check last submission","Last submission QR","Discard draft"};
                list(items,5);
                end(", /  Move   Enter  Open    Del");
                break;
            }
            case View::History: {
                start("History",card?"SD CARD":"SESSION");
                unsigned count=card?stored:entries;
                if (!count) lines(card?"No readable saved entries.":"No recent messages. Use C to read your SD card.");
                else {
                    unsigned first=selected>3?selected-3:0;
                    for (unsigned j=first;j<count && j<first+4;++j) {
                        if (card) snprintf(a,sizeof(a),"Saved text %u%s",j+1,!j?"  Latest":"");
                        else snprintf(a,sizeof(a),"%.8s  %.62s",history[j].source,historyText(j));
                        row(j-first,a,j==selected);
                    }
                }
                end(card?"C Session   Enter Open    Del":"C SD card   Enter Open    Del");
                break;
            }
            case View::Options: {
                start("Settings","ADV");
                const unsigned seconds=delays[delayIndex].seconds;
                if (seconds && seconds%60==0) snprintf(b,sizeof b,"Idle tips: %u min",seconds/60);
                else if (seconds) snprintf(b,sizeof b,"Idle tips: %u sec",seconds);
                else copy(b,"Idle tips: Off");
                const char* items[]={b,"Replay quick tour","Help","Memory",autoWifi?"Auto Wi-Fi: On":"Auto Wi-Fi: Off","L  Lock and reset",
                    listening?"A  Live checks: On":"A  Live checks: Off",sounds?"M  Alert sounds: On":"M  Alert sounds: Off"};
                list(items,8);
                end("A Live   M Sound   L Lock   Del");
                break;
            }
            case View::QR:
                if (share==Share::Zero) {
                    uint8_t publicKey[32]={};
                    if (!adv::device::publicBytes(publicKey) || !screen::zeroQr(publicKey)) {
                        invalidShare("Zero QR unavailable. Try Q.");
                        start("Zero QR unavailable");
                        lines("Press Q for the regular Poke link or Del to go back.");
                        finish("Q Phone QR   Del Back");
                    }
                } else if (share==Share::Direct) {
                    snprintf(a,sizeof a,"%us left",adv::inbox::secondsLeft());
                    screen::qr(qr,"My contact",a,custom);
                } else if (share==Share::Poke)
                    screen::qr(qr,"Poke me",!adv::online()?"Offline link":!listening?"Listen off":
                        !polled?"Checking":pollOK?"Listening":"Check Wi-Fi",custom);
                else screen::qr(qr,proofView?"Verifyum":"Text QR");
                break;
        }
    }

    // Only one worker may use the radio or inbox. A foreground key interrupts
    // the background lookup. Replay it only after the worker has yielded.
    int deferredKey=KEY_NONE;
    bool deferredCtrl=false;
    char deferredName[24]={};
    bool saver(uint32_t idle) {
        const uint32_t delay=delays[delayIndex].seconds*1000;
        if (page==View::Working || page==View::QR || adv::bt::mode()!=adv::bt::Mode::Off ||
            protectedPage() || comparingKey() || tab || !delay || idle<delay) return false;
        const uint32_t frame=(idle-delay)/100;
        if (!asleep || tip!=frame) {
            asleep=true; tip=frame; cursorX=0;
            auto& item=guide[(frame/55)%tools];
            char label[40]={};
            if (haveAlerts()) alertLabel(label,sizeof label);
            screen::saver(frame,*label?label:item.name,*label?"Wake, then N on main menu":item.tip);
        }
        return true;
    }
    void blinkCursor(uint32_t idle) {
        if (!cursorX || asleep) return;
        const bool visible=(idle/500)%2==0;
        if (visible==cursorLit) return;
        cursorLit=visible;
        auto& h=GetHAL();
        h.canvas.fillRect(cursorX,cursorY,6,12,visible?screen::mint:screen::ink);
        h.pushCanvas();
    }
    void askExit() {
        // Keep the underlying view and its input intact. Do not replay a
        // pending confirmation or resume a stopped broadcast on return.
        if (page==View::Bt && adv::bt::mode()!=adv::bt::Mode::Off)
            btOptions(btPage==BtPage::Finding);
        if (polling) adv::cancel();
        deferredKey=KEY_NONE;
        sodium_memzero(deferredName,sizeof deferredName);
        asleep=help=tab=false;
        exitAt=now();
        exitPrompt=true;
        screen::start("Exit aamio?");
        screen::row(0,"Live checks will stop.");
        screen::row(1,"You will lose drafts");
        screen::row(2,"and session history.");
        if (page==View::Working) screen::row(3,"A task may finish.");
        screen::finish("Y Exit   N Stay   Auto stay 20s");
    }
    void stay() {
        exitPrompt=false;
        touched=now();
        // A pending poll still owns the inbox. Its completion redraws the
        // original screen, including any newly queued messages.
        if (polling) {
            screen::start("Resuming...");
            screen::finish("Please wait");
            return;
        }
        if (previewPoke && (std::time(nullptr)<1704067200 || previewItem.until<=std::time(nullptr)))
            clearPreview();
        draw();
    }
    void startChecks(uint32_t t) {
        if (!listening || locked || page==View::Working || page==View::Bt || page==View::LiveIntro ||
            protectedPage() || radio || tab || help || adv::busy() ||
            (polled && t-lastPoll<pollDelay) || !adv::device::unlocked() || !adv::online()) return;
        // Keep direct QR expiry independent of a pending network operation.
        directAt=t;
        directLife=(showingCard() && share==Share::Direct)?adv::inbox::secondsLeft()*1000u:0u;
        polling=adv::begin(Job::Poll,"","",1);
        if (!polling) { polled=true; lastPoll=t; pollOK=false; pollDelay=12000; }
    }
    void tick() {
        auto& h=GetHAL();
        const uint32_t t=now();
        bool paint=false;
        const auto ev=h.keyboard.getLatestKeyEvent();
        const bool pressed=ev.keyCode!=KEY_NONE && ev.state && !ev.isModifier;
        const bool ctrl=(h.keyboard.getModifierMask() & KEY_MOD_LCTRL)!=0;
        if (polling) {
            if (!adv::complete(pollResult,pollAccess)) {
                if (directLife && (t-directAt>=directLife || !adv::online())) {
                    directLife=0;
                    adv::cancel();
                    invalidShare("Contact changed or offline");
                    screen::start("Contact expired");
                    screen::finish("Checking inbox...");
                    return;
                }
                if (pressed && deferredKey==KEY_NONE) {
                    adv::cancel();
                    // Typing must remain responsive during TLS shutdown. Only plain
                    // edits run here. Operations touching the inbox wait for idle.
                    if (!asleep && !help && !previewExpired && !previewPoke && !previewMail && page==View::Edit &&
                        !ctrl && ev.keyCode!=KEY_ENTER && ((ev.keyCode==KEY_BACKSPACE && *input()) ||
                        (ev.keyName && ev.keyName[0]>=' ' && ev.keyName[0]<='~' && !ev.keyName[1]))) {
                        touched=t;
                        editKey(ev.keyCode,ev.keyName,false);
                        draw();
                    } else {
                        deferredKey=ev.keyCode;
                        deferredCtrl=ctrl;
                        copy(deferredName,ev.keyName?ev.keyName:"");
                    }
                } else if (!pressed && !saver(t-touched)) blinkCursor(t-touched);
                return;
            }
            polling=false;
            const bool interrupted=adv::cancelled();
            const auto priorMail=newMail;
            const auto added=pollResult.ok?adv::inbox::takePoll():0u;
            refreshAlerts(); // A completed message can precede cancellation of the other check.
            if (!interrupted) {
                polled=true; lastPoll=t; pollOK=pollResult.ok;
                pollDelay=pollOK?3000:12000;
                if (!pressed && deferredKey==KEY_NONE && canSound() && (added || newMail>priorMail))
                    adv::alertTone(newMail>priorMail ? adv::Alert::Message : adv::Alert::Poke);
            } else polled=false;
            if (asleep) tip=~0u;
            paint=true;
        }
        // Expiry is local, including when Wi-Fi or live checks are off.
        if (inboxOpen && checkLease()) paint=true;
        if (page==View::Bt && adv::bt::mode()!=adv::bt::Mode::Off) {
            adv::bt::tick(t);
            if (adv::bt::mode()==adv::bt::Mode::Off) {
                if (*adv::bt::error()) btPage=BtPage::Problem;
                // Expiry stops the radio. Keep the public key visible until the user leaves.
                touched=now();
                paint=true;
            } else if (t-refresh>=350) { paint=true; refresh=t; }
        }
        if (previewPoke && (std::time(nullptr)<1704067200 || previewItem.until<=std::time(nullptr))) {
            clearPreview();
            // An Enter meant for the preview must never confirm the underlying draft.
            deferredKey=KEY_NONE;
            sodium_memzero(deferredName,sizeof deferredName);
            copy(message,"Invitation expired");
            if (!asleep) draw();
            return;
        }
        if (page==View::Pass && failures && !cursorX && !help && !storageFault && t-viewAt>=250) {
            viewAt=t; paint=true;
        }
        if (protectedPage() && (!locked || *currentPass || *repeat || *pass || page!=View::Pass) && t-touched>=60000) {
            cancelLock(); paint=true;
        }
        // Revalidate the generation before replaying any interrupted confirmation.
        if (!asleep && (showingCard() || page==View::Inbox || page==View::Pokes ||
            page==View::Invite || (page==View::Review && action==Confirm::Peer))) {
            if (showingCard() && !liveShare()) {
                invalidShare("Contact changed or offline");
                draw(); return;
            }
            if (page==View::Invite && (std::time(nullptr)<1704067200 || invite.until<=std::time(nullptr))) {
                deferredKey=KEY_NONE; set(View::Pokes); copy(message,"Expired. Check invitations"); draw(); return;
            }
            // The static Zero code needs no timer redraw. Check validity above
            // on every tick, even when the idle animation is suppressed.
            if (t-viewAt>=1000 && !(page==View::QR && share==Share::Zero)) { viewAt=t; draw(); }
        }
        if (deferredKey!=KEY_NONE) {
            const int k=deferredKey;
            deferredKey=KEY_NONE;
            touched=t;
            if (asleep) asleep=false;
            else if (k==KEY_TAB) help=!help;
            else if (help) help=false;
            else handle(k,deferredName,deferredCtrl);
            sodium_memzero(deferredName,sizeof deferredName);
            draw();
            return;
        }
        if (page==View::Working) {
            finishJob();
            if (page!=View::Working) {
                if (ev.keyCode==KEY_TAB && !ev.state) tab=false;
                draw();
                return;
            }
            if (t-refresh>=150) { paint=true; refresh=t; }
        }
        if (radio && page==View::Radio) {
            if (adv::radio::receive(received,sizeof(received))) {
                remember("ESP-NOW",received);
                message[0]=0;
                offset=0;
                paint=true;
            }
            if (t-refresh>=1000) {
                auto fresh=adv::gps::available();
                if (fresh!=gps) { gps=fresh; message[0]=0; paint=true; }
                refresh=t;
            }
        }
        if (message[0] && t-touched>=3500) { message[0]=0; paint=true; }
        if (ev.keyCode!=KEY_NONE) {
            touched=t;
            if (asleep) {
                asleep=false;
                draw();
                return;
            }
            if (ev.keyCode==KEY_TAB) {
                if (ev.state && !tab) {
                    if (page==View::Bt && adv::bt::mode()!=adv::bt::Mode::Off) {
                        btOptions(btPage==BtPage::Finding);
                        copy(message,"BT Cast stopped");
                    }
                    tab=true; tabAt=t; help=!help;
                }
                else if (!ev.state && tab) { tab=false; if (t-tabAt>=450) help=false; }
                paint=true;
            } else if (ev.state && !ev.isModifier) {
                if (help) help=false;
                else handle(ev.keyCode,ev.keyName,(h.keyboard.getModifierMask() & KEY_MOD_LCTRL)!=0);
                paint=true;
            }
        }
        // handle() can change views and update touched after the initial time sample.
        const uint32_t idle=now()-touched;
        if (!saver(idle) && paint) draw();
        else blinkCursor(idle);
        if (idle>=1000 && ev.keyCode==KEY_NONE) startChecks(t);
    }
};

AppAamio::AppAamio() {
    static AppIcon_t icon(aamio_icon_big,aamio_icon_small);
    setAppInfo().name="aamio";
    setAppInfo().userData=&icon;
}
AppAamio::~AppAamio() {
    if (ui && ui->page==View::Bt) ui->stopBt();
    delete ui;
}
void AppAamio::onOpen() {
    GetHAL().privateInput=true;
    closing=false;
    ui=new (std::nothrow) Panel{};
    if (!ui) { screen::start("Low memory"); screen::finish("G0 (Home)  Exit"); return; }
    ui->delayIndex=idleIndex(pref("idle",1));
    ui->openPanel();
    ui->draw();
}
void AppAamio::onRunning() {
    const bool home=GetHAL().homeButton.wasClicked();
    if (!ui) {
        if (home) close();
        return;
    }
    if (!closing && home) {
        if (ui->exitPrompt) ui->stay();
        else ui->askExit();
        return;
    }
    if (!closing && ui->exitPrompt) {
        const auto key=GetHAL().keyboard.getLatestKeyEvent();
        // At the deadline even Y is stale. Consume the event here so it
        // cannot accept a different confirmation on the underlying page.
        if (ui->now()-ui->exitAt>=20000u) { ui->stay(); return; }
        if (!key.state || key.isModifier || GetHAL().keyboard.getModifierMask()) return;
        if (key.keyCode==KEY_N || key.keyCode==KEY_BACKSPACE) {
            ui->stay();
            return;
        }
        if (key.keyCode!=KEY_Y) return;
        closing=true;
        if (adv::busy()) {
            adv::cancel();
            screen::start("Closing aamio");
            screen::finish("Stopping current task...");
        }
    }
    if (closing) {
        // Consume the final worker result without launching a follow-up
        // operation (for example a pending read after Wi-Fi connects).
        if (adv::busy() && !adv::complete(ui->pollResult,ui->pollAccess)) return;
        if (soundJob(ui->job)) audio::set_keyboard_sfx_enable(true);
        close();
        return;
    }
    ui->tick();
    if (ui->reopen && !adv::busy()) {
        const bool ok=ui->replaced;
        onClose();
        onOpen();
        if (ui) {
            copy(ui->message,ok?"New identity. Unlock again":"Check lock and storage");
            ui->draw();
        }
    }
}
void AppAamio::onClose() {
    screen::releaseQr();
    adv::inbox::close();
    if (ui) {
        if (ui->page==View::Bt) ui->stopBt();
        if (ui->radio) adv::radio::stop();
        sodium_memzero(ui,sizeof(Panel));
        delete ui;
        ui=nullptr;
    }
    GetHAL().privateInput=false;
    auto& c=GetHAL().canvas;
    c.setBaseColor(THEME_COLOR_BG);
    c.setFont(FONT_BASIC);
    c.setTextColor(THEME_COLOR_ICON,THEME_COLOR_BG);
    c.fillScreen(THEME_COLOR_BG);
}
