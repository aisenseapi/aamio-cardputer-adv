/*
 * SPDX-FileCopyrightText: 2026 AI SENSE AS
 * SPDX-License-Identifier: MIT
 */
#include "app_aamio.h"
#include "icons.h"
#include "gps.h"
#include "proof.h"
#include "radio.h"
#include "screen.h"
#include "work.h"
#include "history.h"
#include "inbox.h"
#include <apps/utils/common.h>
#include <apps/utils/audio/audio.h>
#include <apps/utils/theme.h>
#include <hal.h>
#include <sodium.h>
#include <esp_heap_caps.h>
#include <nvs.h>
#include <cstdio>
#include <cstring>
#include <new>

namespace {
using adv::Job;
enum class View { Menu, Tour, Guide, Edit, Review, Working, Output, Wifi, Networks, Remember,
                  Radio, Sound, Verify, History, QR, Options, Templates, Inbox, Cast };
enum class Field { Ask, Board, Id, Proof, Radio, Audio, Local, QR, SSID, Password, Contact, Sealed, Cast };
enum class Confirm { Ask, Broadcast, Location, Play, Listen, Draft, Anchor, Remove, Save,
                     Open, Peer, Send, PlayContact, HearContact, CastText, CastContact };
struct Guide { const char* name; const char* tip; const char* help; };
constexpr Guide guide[] = {
    {"Ask AI","1   Ask a question over Wi-Fi","Type a question or use Ctrl+T for ideas. Enter reviews it. A public hello connects you to the model."},
    {"ESP-NOW","2   Chat on the same channel","Nearby radios can read your text. Use the same channel. No delivery receipt. Enter to write."},
    {"Verifyum","3   Check an ID or URL","Q shows the checked proof. Last submission is yours. A draft needs the same text to resume."},
    {"Text QR","4   Show up to 64 characters","Type text and press Enter. Anyone can read the QR. Never share a password this way."},
    {"Earshot","5   Send text as sound","Pick the same band on both devices. Start Listen first. Anyone close by can hear or decode your text."},
    {"Board","6   Read public posts","Read needs and offers. Enter a word or #tag to filter locally. Leave it empty to see recent posts."},
    {"Help","7   Browse the key guide","Use , and / to browse. Enter opens the tool. Tap Tab to toggle help or hold it for a quick look."},
    {"Local test","8   Check a local receipt","Two temporary peers on this ADV exchange a message and a receipt. It never leaves the device."},
    {"History","9   Reopen text and proof","Session entries clear on exit. Save selected text on a private SD card. V opens proof options."},
    {"Wi-Fi","W   Manage saved Wi-Fi","Auto Wi-Fi joins on open and retries once. W finds networks. Enter connects once. Y saves."},
    {"Settings","S   Auto Wi-Fi and idle tips","Set Auto Wi-Fi, change the screen saver delay or replay the tour. Home closes aamio."},
    {"Messages","M   Open a sealed inbox","Open your inbox, then share its QR. I opens IR Cast. Compare the full key before replying."},
    {"IR Cast","I   Aim at an IR receiver","Start the receiver. Aim the ADV at it. Text is public. M opens Messages for a contact."}
};
constexpr unsigned tools = sizeof(guide) / sizeof(guide[0]);
constexpr unsigned delays[] = {15,30,60,120,0};
constexpr const char* bands[] = {"Audible","High","Ultra"};
constexpr const char* fields[] = {"Ask AI","Board filter","Verifyum ID","Proof text","ESP-NOW",
    "Play text","Local test","Text QR","Network name","Wi-Fi password","Contact","Sealed message","IR Cast text"};
constexpr const char* examples[] = {"Explain GPS in one sentence.", "How does ESP-NOW work?",
    "Give me a short packing list.", "Write a two-line poem."};
constexpr const char* tour[] = {
    "Use , and / to browse or press a number. Enter selects. Hold Tab anywhere for help.",
    "1 opens Ask AI. Saved Wi-Fi connects on open. After reconnecting, check the draft and send.",
    "M opens sealed messages. Public text options are 2 ESP-NOW, 5 Earshot and I IR Cast.",
    "3 opens Verifyum. Press V on a message for proof options. Home returns to the launcher."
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
bool nextKey(int k) { return k == KEY_SLASH || k == KEY_DOT; }
bool prevKey(int k) { return k == KEY_COMMA || k == KEY_SEMICOLON; }
unsigned moveIndex(unsigned current, unsigned count, int key) {
    if (!count) return 0;
    return (current + count + (nextKey(key) ? 1 : prevKey(key) ? -1 : 0)) % count;
}
const char* initial(Field f) { return f == Field::Local ? "Hello from my ADV!" : ""; }
unsigned limit(Field field) {
    switch (field) {
        case Field::QR: case Field::Contact: return 64;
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
    Field field = Field::Ask;
    Confirm action = Confirm::Ask;
    Job job = Job::None, pending = Job::None;
    adv::Result result;
    adv::Access access;
    unsigned tool = 0, selected = 0, band = 0, delayIndex = 0, offset = 0, wizard = 0;
    unsigned total = 0, stored = 0, tip = 0;
    uint32_t touched = 0, tabAt = 0, refresh = 0;
    bool help = false, tab = false, asleep = false, radio = false, gps = false;
    bool saveOnJoin = false, otherNetwork = false;
    bool autoWifi = true, pauseWifi = false, startingWifi = false;
    View firstPage = View::Menu;
    bool proofView = false, textView = false, card = false;
    bool proofExcerpt = false, radioHistory = false;
    unsigned qrIndex = 0, qrOffset = 0, historyIndex = 0;
    uint32_t positionAt = 0;
    char checking[27] = {};
    char draft[201] = {}, wifi[65] = {}, ssid[33] = {}, qr[65] = {}, proof[1537] = {};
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
        page=v;
        selected=at;
        offset=0;
        message[0]=0;
        help=false;
        touched=now();
    }
    void home() {
        lastJob=Job::None;
        if (radio) adv::radio::stop();
        radio = false;
        pending=Job::None;
        saveOnJoin=false;
        sodium_memzero(wifi,sizeof(wifi));
        sodium_memzero(draft,sizeof(draft));
        sodium_memzero(proof,sizeof(proof));
        location[0]=received[0]=0;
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
    void showQr(const char* value, bool isProof) {
        if (strlen(value)>64 || !*value) { copy(message,"QR needs 1 to 64 characters"); return; }
        copy(qr,value);
        proofView=isProof;
        openQr();
    }
    void wifiMenu(Job resume) {
        pending=resume;
        auto name=GetHAL().getSettings().GetString("wifi_ssid","");
        copy(ssid,name.c_str());
        set(View::Wifi,ssid[0] ? 0 : 1);
    }
    void openPanel() {
        firstPage=pref("tour",0)?View::Menu:View::Tour;
        set(firstPage);
        autoWifi=pref("autowifi",1)!=0;
        if (!autoWifi || adv::online()) return;
        const auto name=GetHAL().getSettings().GetString("wifi_ssid","");
        if (name.empty()) return;
        copy(ssid,name.c_str());
        startingWifi=true;
        joinSaved();
        if (page!=View::Working) startingWifi=false;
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
        if (!adv::begin(kind,data,password,band)) {
            if (sound) audio::set_keyboard_sfx_enable(true);
            if (castJob(kind)) {
                lastJob=kind;
                result.ok=false;
                copy(result.text,"Not enough memory. Nothing was sent. R reviews before retrying.");
                output("IR Cast",View::Cast);
                return;
            }
            if (kind==Job::JoinSaved) {
                if (startingWifi) set(firstPage);
                else wifiMenu(pending);
                copy(message,"Low memory. W for Wi-Fi");
                return;
            }
            notice("Low memory","Close other apps and retry. Nothing was sent.",View::Menu);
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
            case 9: wifiMenu(Job::None); break;
            case 10: set(View::Options); break;
            case 11: set(View::Inbox); break;
            case 12: set(View::Cast); break;
        }
    }
    void reviewMyContact() {
        if (!adv::inbox::contact(qr)) {
            pick(11);
            copy(message,"Open inbox, then I for IR Cast");
            return;
        }
        review(Confirm::CastContact);
    }
    void finishJob() {
        if (!adv::complete(result,access)) return;
        const auto done=job;
        job=Job::None;
        lastJob=done;
        if (soundJob(done)) audio::set_keyboard_sfx_enable(true);
        const bool stopped=adv::cancelled();
        if (castJob(done)) {
            if (stopped && !result.ok)
                copy(result.text,"Stopped. Check the other screen before trying again.");
            if (!result.text[0])
                copy(result.text,result.ok?"Check the other screen. No receipt.":"Aim at the receiver and retry.");
            output(result.detail[0]?result.detail:"IR Cast",View::Cast);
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
        if (done==Job::JoinSaved && startingWifi) {
            startingWifi=false;
            pauseWifi=stopped || !result.ok;
            set(firstPage);
            if (firstPage==View::Menu)
                copy(message,stopped?"Skipped. W for Wi-Fi":result.ok?"Wi-Fi connected":
                    adv::online()?"Online. Check clock":"Offline. W for Wi-Fi");
            return;
        }
        if ((done==Job::JoinSaved && !result.ok) || (stopped && (connecting || done==Job::Scan))) {
            pauseWifi=true;
            wifiMenu(pending);
            selected=1;
            copy(message,stopped?"Stopped. Choose a network":adv::online()?
                "Clock not set. Check internet":"Offline. Enter finds networks");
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
        if (done==Job::Scan && result.ok) { set(View::Networks); return; }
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
        if (connecting || done==Job::Scan) {
            if (joined) copy(result.text,joined);
            output(result.detail,result.ok ? View::Menu : View::Wifi);
            return;
        }
        if (!result.text[0]) copy(result.text,result.detail);
        if (inboxJob(done) || done==Job::PlayContact || done==Job::HearContact) {
            if (result.ok && done==Job::HearContact && adv::inbox::valid(result.text)) {
                copy(peer,result.text);
                review(Confirm::Peer);
                return;
            }
            if (done==Job::Open && result.ok) {
                char contact[65]={};
                set(View::Inbox);
                if (adv::inbox::contact(contact)) { showQr(contact,false); return; }
            }
            if (done==Job::Read && result.ok) remember(result.textChanged?"Excerpt":"Inbox",result.text,result.textChanged);
            if (done==Job::Send && result.ok) remember("Sent",draft);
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
                if (adv::inbox::valid(draft)) { copy(peer,draft); review(Confirm::Peer); }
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
            case Confirm::Peer: edit(Field::Sealed); break;
            case Confirm::Send: launch(Job::Send,draft,peer); break;
            case Confirm::PlayContact: launch(Job::PlayContact); break;
            case Confirm::HearContact: launch(Job::HearContact); break;
            case Confirm::Ask: launch(Job::Ask,draft); break;
            case Confirm::Play: launch(Job::Play,draft,""); break;
            case Confirm::CastText: launch(Job::CastText,draft); break;
            case Confirm::CastContact: {
                char current[65]={};
                if (!adv::inbox::contact(current) || strcmp(qr,current)) {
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
    void retreat() {
        if (page==View::Working) { adv::cancel(); return; }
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
            if (before==Job::Open || before==Job::Read) set(View::Inbox);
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
        else if (page==View::Edit && (field==Field::Contact || field==Field::Sealed)) set(View::Inbox);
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
        char contact[65]={};
        const bool active=adv::inbox::contact(contact);
        if (selected==6) { band=(band+1)%3; return; }
        if (!active) { review(Confirm::Open); return; }
        switch(selected) {
            case 0: showQr(contact,false); break;
            case 1: launch(Job::Read); break;
            case 2:
                if (adv::inbox::sender(peer)) review(Confirm::Peer);
                else copy(message,"Read a signed message first");
                break;
            case 3: edit(Field::Contact); break;
            case 4: review(Confirm::PlayContact); break;
            case 5: review(Confirm::HearContact); break;
            case 7: copy(result.text,contact); result.ok=true; output("My contact",View::Inbox); break;
        }
    }
    void selectNetwork() {
        if (selected==0) {
            joinSaved();
        } else if (selected==1) launch(Job::Scan);
        else if (selected==2) edit(Field::SSID);
        else {
            if (adv::online()) { pauseWifi=true; GetHAL().wifiDisconnect(); set(View::Wifi); }
            else copy(message,"Wi-Fi is already offline");
        }
    }
    void editKey(int key, const char* name, bool ctrl) {
        char* buf=input();
        unsigned len=strlen(buf);
        message[0]=0;
        if (ctrl) {
            if (key==KEY_B) retreat();
            else if (field==Field::Ask && key==KEY_T) set(View::Templates);
            else if ((field==Field::Local || field==Field::QR) && key==KEY_Q) showQr(subject(),false);
            else if (field==Field::Local && key==KEY_E) launch(Job::Silent);
        } else if (key==KEY_ENTER) submit();
        else if (key==KEY_BACKSPACE) {
            if (len) buf[len-1]=0;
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
        if (page==View::Edit) { editKey(k,name,ctrl); return; }
        if (k==KEY_BACKSPACE || (ctrl && k==KEY_B)) { retreat(); return; }
        if (page==View::Working) return;
        switch (page) {
            case View::Menu:
                if (k>=KEY_1 && k<=KEY_9) pick(k-KEY_1);
                else if (k==KEY_W) pick(9);
                else if (k==KEY_V) pick(2);
                else if (k==KEY_S) pick(10);
                else if (k==KEY_M) pick(11);
                else if (k==KEY_I) pick(12);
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
            case View::QR: if (enter) retreat(); break;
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
                if (k==KEY_I) { pick(12); selected=1; }
                else if (enter) inboxChoice();
                else selected=moveIndex(selected,8,k);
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
            case View::Wifi:
                if (enter) selectNetwork(); else selected=moveIndex(selected,4,k);
                break;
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
                if (enter && selected==0) { delayIndex=(delayIndex+1)%5; pref("idle",delayIndex,true); }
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
                } else selected=moveIndex(selected,5,k);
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

    void draw() {
        using namespace screen;
        auto end=[this](const char* hint) { finish(*message ? message : hint); };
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
        if (help) {
            bool proofHelp=page==View::Verify || (page==View::QR && proofView) ||
                (page==View::Output && back==View::Verify) ||
                (page==View::Working && (job==Job::Check || job==Job::Saved || job==Job::Anchor)) ||
                (page==View::Review && (action==Confirm::Draft || action==Confirm::Anchor || action==Confirm::Remove));
            start(proofHelp?"Verifyum":guide[tool].name,"HELP");
            if (page==View::Remember) lines("Enter connects once. Y saves after joining. Use SetWiFi to replace a different network.");
            else if (page==View::Edit && field==Field::Password) lines("Type the password. Enter opens save options. Ctrl+B goes back. Tab returns here.");
            else if (page==View::Edit && field==Field::Ask) lines("Fn + / types a ?. Ctrl+T opens ideas. Ctrl+B goes back. Enter reviews your question.");
            else if (page==View::Edit && field==Field::Cast) lines("Use up to 128 printable ASCII characters. Enter reviews public text. Ctrl+B discards it.");
            else if (page==View::Review && (action==Confirm::CastText || action==Confirm::CastContact))
                lines("Aim at the IR receiver. Y sends once. N goes back. Check the other screen. No receipt.");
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
            finish("Tab  Return       Home  Exit");
            return;
        }
        switch(page) {
            case View::Menu: {
                snprintf(a,sizeof(a),"%u/%u",tool+1,tools);
                start("aamio",a);
                for (int i=0;i<4;++i) {
                    unsigned j=(tool+tools+i-1)%tools;
                    snprintf(a,sizeof(a)," %c   %s",guide[j].tip[0],guide[j].name);
                    row(i,a,i==1);
                }
                end(", /  Move   Enter  Open   Tab ?");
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
                start("Quick tour",a);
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
                    if (field==Field::Local) { row(0,initial(field)); row(2,"Type to replace sample"); }
                    else if (field==Field::Ask) { row(0,"Type your question"); row(2,"Ctrl+T  Try an idea"); }
                    else if (field==Field::Board) { row(0,"Word or #tag"); row(2,"Blank shows all"); }
                    else if (field==Field::Password) { row(0,ssid); row(2,"Blank if open network"); }
                    else if (field==Field::Radio) { row(0,"Nearby public message"); row(2,"Enter to review"); }
                    else if (field==Field::Cast) { row(0,"Public infrared text"); row(2,"No private details"); }
                    else if (field==Field::Id) { row(0,"ID or viewer URL"); row(2,"Enter to check online"); }
                    else if (field==Field::Proof) lines("Type exact text. Reuse it to open a saved draft.");
                    else if (field==Field::Contact) lines("Type the address, a space and the full key. Or use Hear contact.");
                    else if (field==Field::Sealed) { row(0,"Sealed to"); row(1,peer+21); row(2,peer+45); }
                    else if (field==Field::SSID) row(0,"Enter network name");
                    else row(0,"Type a message");
                } else {
                    int start=length>91 ? (length/23-3)*23 : 0;
                    for (int i=0;i<4 && start+i*23<=length;++i) {
                        int base=start+i*23;
                        int n=length-base>23?23:length-base;
                        if (field==Field::Password) memset(a,'*',n);
                        else memcpy(a,buf+base,n);
                        a[n]=0;
                        row(i,a);
                    }
                    GetHAL().canvas.fillRect(7+8*(length%23),25+17*((length-start)/23),2,12,mint);
                }
                end(field==Field::Password?"Enter  Next      Ctrl+B  Back":
                    field==Field::Local?"Enter  Test   Ctrl+Q  QR   Tab":
                    field==Field::Ask || field==Field::Cast?"Enter  Review   Ctrl+B  Back":
                    "Enter  Next     Ctrl+B  Back");
                break;
            }
            case View::Review: {
                start(action==Confirm::Location?"Public location":action==Confirm::Anchor?"Verifyum":"Review",
                      action==Confirm::Ask?"ASK AI":"CONFIRM");
                switch(action) {
                    case Confirm::Open: lines("Create a 1-hour inbox? Its key stays in RAM. Leaving aamio ends access."); break;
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
                lines(a,0,2);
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
                snprintf(a,sizeof(a),"Saved: %.17s",ssid[0]?ssid:"none");
                const char* items[]={a,"Find networks","Enter network name","Disconnect"};
                list(items,4);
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
                start("Messages",active?"SESSION":"SEALED");
                snprintf(a,sizeof(a),"Band: %s",bands[band]);
                const char* items[]={active?"My contact QR":"Open inbox","Check inbox","Reply to sender",
                      "Type contact","Play my contact","Hear contact",a,"Compare my key"};
                list(items,8);
                end(active?", / Move   Enter Open  I IR Cast":"Open inbox first.   Del  Back");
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
                start("Earshot","PUBLIC");
                snprintf(a,sizeof(a),"Band: %s",bands[band]);
                const char* items[]={a,"Play text","Listen for text","Silent test (High)"};
                list(items,4);
                end(", /  Move   Enter  Choose  Del");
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
                        else snprintf(a,sizeof(a),"%.8s  %.14s",history[j].source,historyText(j));
                        row(j-first,a,j==selected);
                    }
                }
                end(card?"C Session   Enter Open    Del":"C SD card   Enter Open    Del");
                break;
            }
            case View::Options: {
                start("Settings","ADV");
                if (delays[delayIndex]) snprintf(b,sizeof(b),"Idle tips: %u sec",delays[delayIndex]);
                else copy(b,"Idle tips: Off");
                const char* items[]={b,"Replay quick tour","Help","Memory",autoWifi?"Auto Wi-Fi: On":"Auto Wi-Fi: Off"};
                list(items,5);
                end("Enter  Change / open       Del");
                break;
            }
            case View::QR: screen::qr(qr,proofView?"Verifyum":tool==11?"My contact":"Text QR"); break;
        }
    }

    void tick() {
        auto& h=GetHAL();
        const uint32_t t=now();
        auto ev=h.keyboard.getLatestKeyEvent();
        bool paint=false;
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
                if (ev.state && !tab) { tab=true; tabAt=t; help=!help; }
                else if (!ev.state && tab) { tab=false; if (t-tabAt>=450) help=false; }
                paint=true;
            } else if (ev.state && !ev.isModifier) {
                if (help) help=false;
                else handle(ev.keyCode,ev.keyName,(h.keyboard.getModifierMask() & KEY_MOD_LCTRL)!=0);
                paint=true;
            }
        }
        const uint32_t delay=delays[delayIndex]*1000;
        // handle() can change views and update touched after the initial time sample.
        const uint32_t idle=now()-touched;
        if (page!=View::Working && !tab && delay && idle>=delay) {
            uint32_t frame=(idle-delay)/100;
            if (!asleep || tip!=frame) {
                asleep=true; tip=frame;
                auto& item=guide[(frame/55)%tools];
                screen::saver(frame,item.name,item.tip);
            }
            return;
        }
        if (paint) draw();
    }
};

AppAamio::AppAamio() {
    static AppIcon_t icon(aamio_icon_big,aamio_icon_small);
    setAppInfo().name="aamio";
    setAppInfo().userData=&icon;
}
AppAamio::~AppAamio() { delete ui; }
void AppAamio::onOpen() {
    GetHAL().privateInput=true;
    closing=false;
    ui=new (std::nothrow) Panel{};
    if (!ui) { screen::start("Low memory"); screen::finish("Home  Return to launcher"); return; }
    ui->delayIndex=pref("idle",0)%5;
    ui->openPanel();
    ui->draw();
}
void AppAamio::onRunning() {
    if (GetHAL().homeButton.wasClicked() && !closing) {
        if (!adv::busy()) { close(); return; }
        closing=true;
        adv::cancel();
    }
    if (ui) ui->tick();
    if (closing && !adv::busy()) close();
}
void AppAamio::onClose() {
    adv::inbox::close();
    if (ui) {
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
