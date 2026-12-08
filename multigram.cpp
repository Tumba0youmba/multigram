// =====================================================================
//  MULTIGRAM — клиент Telegram в одном файле (C++17 + TDLib).
//
//  Запуск: ./multigram  ->  вводите номер телефона  ->  код  ->  видите ВСЕ чаты.
//
//  Сборка (после установки TDLib, см. ниже):
//    g++ -std=c++17 -O2 multigram.cpp -o multigram \
//        -I/путь/к/td/tdlib/include -L/путь/к/td/tdlib/lib -ltdjson \
//        -Wl,-rpath,/путь/к/td/tdlib/lib
//
//  Установка TDLib (один раз):
//    git clone https://github.com/tdlib/td.git && cd td && mkdir build && cd build
//    cmake -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=../tdlib ..
//    cmake --build . --target install -j4
//
//  api_id / api_hash берутся на https://my.telegram.org (API development tools).
//  Впишите их ниже ИЛИ задайте TG_API_ID / TG_API_HASH, ИЛИ программа спросит сама.
// =====================================================================

#include <td/telegram/td_json_client.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <deque>
#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using ll = long long;

static int API_ID = 0;            // <- можно вписать сюда
static std::string API_HASH = ""; // <- и сюда

// ---------------------------------------------------------------------
//  Мини-JSON (парсер + сериализатор). Числа хранятся строкой — без потери int64.
// ---------------------------------------------------------------------
struct Json {
  enum T { TNull, TBool, TNum, TStr, TArr, TObj } t = TNull;
  std::string s;
  bool b = false;
  std::vector<Json> a;
  std::map<std::string, Json> o;

  static const Json &nul() { static Json n; return n; }
  const Json &operator[](const std::string &k) const {
    if (t == TObj) { auto it = o.find(k); if (it != o.end()) return it->second; }
    return nul();
  }
  Json &operator[](const std::string &k) {
    if (t != TObj) { *this = Json(); t = TObj; }
    return o[k];
  }
  const std::vector<Json> &arr() const { static std::vector<Json> e; return t == TArr ? a : e; }
  bool isObj() const { return t == TObj; }
  bool isNull() const { return t == TNull; }
  std::string str() const {
    if (t == TStr || t == TNum) return s;
    if (t == TBool) return b ? "true" : "false";
    return "";
  }
  ll i() const {
    if (t == TStr || t == TNum) { try { return std::stoll(s); } catch (...) {} }
    return t == TBool ? (b ? 1 : 0) : 0;
  }
  bool flag() const { return t == TBool && b; }
  std::string type() const { return (*this)["@type"].str(); }

  std::string dump() const {
    switch (t) {
      case TNull: return "null";
      case TBool: return b ? "true" : "false";
      case TNum: return s.empty() ? "0" : s;
      case TStr: return quote(s);
      case TArr: { std::string r = "["; bool f = true; for (auto &x : a) { if (!f) r += ","; f = false; r += x.dump(); } return r + "]"; }
      case TObj: { std::string r = "{"; bool f = true; for (auto &kv : o) { if (!f) r += ","; f = false; r += quote(kv.first) + ":" + kv.second.dump(); } return r + "}"; }
    }
    return "null";
  }
  static std::string quote(const std::string &x) {
    std::string r = "\"";
    for (unsigned char c : x) {
      if (c == '"') r += "\\\"";
      else if (c == '\\') r += "\\\\";
      else if (c == '\n') r += "\\n";
      else if (c == '\r') r += "\\r";
      else if (c == '\t') r += "\\t";
      else if (c < 0x20) { char buf[8]; snprintf(buf, sizeof buf, "\\u%04x", c); r += buf; }
      else r += (char)c;
    }
    return r + "\"";
  }

  struct Parser {
    const std::string &s;
    size_t i = 0;
    explicit Parser(const std::string &x) : s(x) {}
    void ws() { while (i < s.size() && isspace((unsigned char)s[i])) i++; }
    unsigned hex4() {
      unsigned v = 0;
      for (int k = 0; k < 4 && i < s.size(); k++) { char c = s[i++]; v = v * 16 + (isdigit((unsigned char)c) ? c - '0' : (tolower(c) - 'a' + 10)); }
      return v;
    }
    static void utf8(std::string &o, unsigned cp) {
      if (cp < 0x80) o += (char)cp;
      else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
      else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
      else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    }
    std::string str() {
      std::string out; i++;
      while (i < s.size() && s[i] != '"') {
        char c = s[i++];
        if (c == '\\' && i < s.size()) {
          char d = s[i++];
          switch (d) {
            case 'n': out += '\n'; break;
            case 't': out += '\t'; break;
            case 'r': out += '\r'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'u': {
              unsigned cp = hex4();
              if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                i += 2; unsigned lo = hex4(); cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
              }
              utf8(out, cp); break;
            }
            default: out += d;
          }
        } else out += c;
      }
      i++;
      return out;
    }
    Json val() {
      ws();
      Json j;
      if (i >= s.size()) return j;
      char c = s[i];
      if (c == '{') {
        i++; j.t = TObj; ws();
        if (i < s.size() && s[i] == '}') { i++; return j; }
        while (i < s.size()) {
          ws(); if (s[i] != '"') break;
          std::string k = str(); ws();
          if (s[i] == ':') i++;
          j.o[k] = val(); ws();
          if (s[i] == ',') { i++; continue; }
          if (s[i] == '}') i++;
          break;
        }
      } else if (c == '[') {
        i++; j.t = TArr; ws();
        if (i < s.size() && s[i] == ']') { i++; return j; }
        while (i < s.size()) {
          j.a.push_back(val()); ws();
          if (s[i] == ',') { i++; continue; }
          if (s[i] == ']') i++;
          break;
        }
      } else if (c == '"') { j.t = TStr; j.s = str(); }
      else if (s.compare(i, 4, "true") == 0) { i += 4; j.t = TBool; j.b = true; }
      else if (s.compare(i, 5, "false") == 0) { i += 5; j.t = TBool; }
      else if (s.compare(i, 4, "null") == 0) { i += 4; }
      else {
        size_t st = i;
        while (i < s.size() && (isdigit((unsigned char)s[i]) || strchr("+-.eE", s[i]))) i++;
        if (i == st) i++;
        j.t = TNum; j.s = s.substr(st, i - st);
      }
      return j;
    }
  };
  static Json parse(const std::string &x) { Parser p(x); return p.val(); }
};

static Json jS(const std::string &x) { Json j; j.t = Json::TStr; j.s = x; return j; }
static Json jN(ll x) { Json j; j.t = Json::TNum; j.s = std::to_string(x); return j; }
static Json jB(bool x) { Json j; j.t = Json::TBool; j.b = x; return j; }
static Json jA() { Json j; j.t = Json::TArr; return j; }
static Json jO(const std::string &type) { Json j; j.t = Json::TObj; j.o["@type"] = jS(type); return j; }

// ---------------------------------------------------------------------
//  Утилиты текста и времени
// ---------------------------------------------------------------------
static std::string ulower(const std::string &s) {  // ASCII + кириллица
  std::string o;
  for (size_t i = 0; i < s.size();) {
    unsigned char c = s[i];
    if (c < 0x80) { o += (char)tolower(c); i++; }
    else if (c == 0xD0 && i + 1 < s.size()) {
      unsigned cp = ((c & 0x1F) << 6) | ((unsigned char)s[i + 1] & 0x3F);
      if (cp >= 0x410 && cp <= 0x42F) cp += 32; else if (cp >= 0x400 && cp <= 0x40F) cp += 80;
      o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); i += 2;
    } else { o += (char)c; i++; }
  }
  return o;
}

static std::string clip(std::string s, size_t n) {
  for (auto &c : s) if (c == '\n' || c == '\r') c = ' ';
  size_t cnt = 0, i = 0;
  while (i < s.size()) {
    if (((unsigned char)s[i] & 0xC0) != 0x80) { if (cnt == n) break; cnt++; }
    i++;
  }
  return i < s.size() ? s.substr(0, i) + "…" : s;
}

static std::string fmtTime(ll d, bool full = false) {
  time_t t = (time_t)d;
  std::tm *l = std::localtime(&t);
  char buf[32];
  std::strftime(buf, sizeof buf, full ? "%d.%m.%Y %H:%M" : "%H:%M", l);
  return buf;
}

static bool isNumber(const std::string &s) {
  if (s.empty()) return false;
  size_t i = (s[0] == '-') ? 1 : 0;
  if (i == s.size()) return false;
  for (; i < s.size(); i++) if (!isdigit((unsigned char)s[i])) return false;
  return true;
}

static void splitFirst(const std::string &in, std::string &first, std::string &rest) {
  size_t p = in.find_first_not_of(' ');
  if (p == std::string::npos) { first.clear(); rest.clear(); return; }
  size_t q = in.find(' ', p);
  if (q == std::string::npos) { first = in.substr(p); rest.clear(); return; }
  first = in.substr(p, q - p);
  size_t r = in.find_first_not_of(' ', q);
  rest = r == std::string::npos ? "" : in.substr(r);
}

static std::string contentText(const Json &c) {
  std::string t = c.type();
  if (t == "messageText") return c["text"]["text"].str();
  auto cap = [&](const std::string &tag) {
    std::string x = c["caption"]["text"].str();
    return "[" + tag + "]" + (x.empty() ? "" : " " + x);
  };
  if (t == "messagePhoto") return cap("фото");
  if (t == "messageVideo") return cap("видео");
  if (t == "messageAnimation") return cap("gif");
  if (t == "messageVoiceNote") return cap("голосовое");
  if (t == "messageVideoNote") return "[кружок]";
  if (t == "messageAudio") return cap("аудио");
  if (t == "messageDocument") return cap("файл " + c["document"]["file_name"].str());
  if (t == "messageSticker") return "[стикер " + c["sticker"]["emoji"].str() + "]";
  if (t == "messageLocation") return "[геопозиция]";
  if (t == "messageContact") return "[контакт " + c["contact"]["first_name"].str() + "]";
  if (t == "messagePoll") {
    const Json &q = c["poll"]["question"];
    return "[опрос] " + (q.isObj() ? q["text"].str() : q.str());
  }
  if (t == "messageDice") return "[кубик " + c["emoji"].str() + "]";
  if (t == "messageCall") return "[звонок]";
  if (t.empty()) return "";
  return "[" + t + "]";
}

static ll fileIdOf(const Json &c) {
  std::string t = c.type();
  if (t == "messagePhoto") { auto &sz = c["photo"]["sizes"].arr(); if (!sz.empty()) return sz.back()["photo"]["id"].i(); }
  if (t == "messageDocument") return c["document"]["document"]["id"].i();
  if (t == "messageVideo") return c["video"]["video"]["id"].i();
  if (t == "messageAudio") return c["audio"]["audio"]["id"].i();
  if (t == "messageVoiceNote") return c["voice_note"]["voice"]["id"].i();
  if (t == "messageAnimation") return c["animation"]["animation"]["id"].i();
  if (t == "messageVideoNote") return c["video_note"]["video"]["id"].i();
  if (t == "messageSticker") return c["sticker"]["sticker"]["id"].i();
  return 0;
}

// ---------------------------------------------------------------------
//  Приложение
// ---------------------------------------------------------------------
struct Account {
  std::string name;
  int cid = 0;
  std::string state;
  int pending = 0;  // 0 нет, 1 телефон, 2 код, 3 пароль
  bool ready = false;
  ll cur = 0, meId = 0;
  std::map<ll, Json> chats, users;
  std::set<ll> asked;
  std::map<ll, ll> order;  // chat_id -> порядок в главном списке
  std::vector<ll> listing; // последний показанный список (для /open N)
  // свои функции
  std::string autoreply;
  std::map<ll, time_t> replied;
  std::set<std::string> watch;
  std::map<ll, int> inCount;
  int outCount = 0;
  bool quiet = false;

  const Json &chat(ll id) const { auto it = chats.find(id); return it == chats.end() ? Json::nul() : it->second; }
};

class App {
 public:
  void run() {
    initCredentials();
    td_execute("{\"@type\":\"setLogVerbosityLevel\",\"new_verbosity_level\":1}");
    std::cout << "=== MULTIGRAM ===  (/help — список команд)\n";
    addAccount("main");

    std::thread([this] {
      std::string line;
      while (std::getline(std::cin, line)) { std::lock_guard<std::mutex> lk(mu_); lines_.push_back(line); }
    }).detach();

    while (running_) {
      drain();
      const char *res = td_receive(0.2);
      if (!res) continue;
      Json r = Json::parse(res);
      int cid = (int)r["@client_id"].i();
      const Json &ex = r["@extra"];
      if (!ex.isNull()) {
        auto it = handlers_.find(ex.i());
        if (it != handlers_.end()) {
          H h = std::move(it->second);
          handlers_.erase(it);
          if (r.type() == "error" && !h.selfErr) std::cout << "⚠ Ошибка: " << r["message"].str() << "\n";
          else if (h.cb) h.cb(r);
        }
        continue;
      }
      auto ai = accounts_.find(cid);
      if (ai != accounts_.end()) onUpdate(ai->second, r);
      if (accounts_.empty()) running_ = false;
    }
  }

 private:
  using Cb = std::function<void(const Json &)>;
  struct H { Cb cb; bool selfErr; };

  std::map<int, Account> accounts_;
  std::map<ll, H> handlers_;
  ll reqId_ = 0;
  std::string active_;
  std::mutex mu_;
  std::deque<std::string> lines_;
  bool running_ = true;

  // ---------- запросы ----------
  void rq(Account &a, Json req, Cb cb = nullptr, bool selfErr = false) {
    ll id = ++reqId_;
    req["@extra"] = jN(id);
    handlers_[id] = H{std::move(cb), selfErr};
    td_send(a.cid, req.dump().c_str());
  }

  void initCredentials() {
    if (const char *e = std::getenv("TG_API_ID")) API_ID = std::atoi(e);
    if (const char *e = std::getenv("TG_API_HASH")) API_HASH = e;
    if (API_ID == 0 || API_HASH.empty()) {
      std::cout << "Нужны api_id и api_hash (https://my.telegram.org -> API development tools).\napi_id: ";
      std::string x; std::getline(std::cin, x); API_ID = std::atoi(x.c_str());
      std::cout << "api_hash: "; std::getline(std::cin, API_HASH);
    }
  }

  Account *activeAcc() {
    for (auto &kv : accounts_) if (kv.second.name == active_) return &kv.second;
    return nullptr;
  }

  void addAccount(const std::string &name) {
    for (auto &kv : accounts_) if (kv.second.name == name) { std::cout << "Имя занято\n"; return; }
    Account a; a.name = name; a.cid = td_create_client_id();
    int cid = a.cid;
    accounts_[cid] = a;
    active_ = name;
    td_send(cid, "{\"@type\":\"getOption\",\"name\":\"version\"}");  // запускает клиент
  }

  // ---------- авторизация ----------
  void prompt(Account &a) {
    if (a.state == "authorizationStateWaitPhoneNumber") { a.pending = 1; std::cout << "[" << a.name << "] Введите номер телефона (например +380991234567): "; }
    else if (a.state == "authorizationStateWaitCode") { a.pending = 2; std::cout << "[" << a.name << "] Введите код из Telegram: "; }
    else if (a.state == "authorizationStateWaitPassword") { a.pending = 3; std::cout << "[" << a.name << "] Введите пароль двухэтапной защиты: "; }
    std::cout << std::flush;
  }

  void onAuth(Account &a, const Json &s) {
    a.state = s.type();
    const std::string &t = a.state;
    Account *ap = &a;
    if (t == "authorizationStateWaitTdlibParameters") {
      Json r = jO("setTdlibParameters");
      r["use_test_dc"] = jB(false);
      r["database_directory"] = jS("tdlib_" + a.name);
      r["files_directory"] = jS("tdlib_" + a.name + "/files");
      r["use_file_database"] = jB(true);
      r["use_chat_info_database"] = jB(true);
      r["use_message_database"] = jB(true);
      r["use_secret_chats"] = jB(true);
      r["api_id"] = jN(API_ID);
      r["api_hash"] = jS(API_HASH);
      r["system_language_code"] = jS("ru");
      r["device_model"] = jS("Desktop");
      r["system_version"] = jS("Linux");
      r["application_version"] = jS("1.0");
      rq(a, r, [this, ap](const Json &x) { if (x.type() == "error") std::cout << "⚠ " << x["message"].str() << "\n"; }, true);
    } else if (t == "authorizationStateWaitEncryptionKey") {
      Json r = jO("checkDatabaseEncryptionKey"); r["encryption_key"] = jS("");
      rq(a, r);
    } else if (t == "authorizationStateWaitPhoneNumber" || t == "authorizationStateWaitCode" ||
               t == "authorizationStateWaitPassword") {
      prompt(a);
    } else if (t == "authorizationStateReady") {
      a.ready = true; a.pending = 0;
      std::cout << "\n✅ [" << a.name << "] Вход выполнен. Загружаю чаты...\n";
      rq(a, jO("getMe"), [ap](const Json &u) { ap->meId = u["id"].i(); ap->users[u["id"].i()] = u; });
      loadAll(a);
    } else if (t == "authorizationStateClosed") {
      std::cout << "[" << a.name << "] закрыт\n";
      accounts_.erase(a.cid);
    } else if (t == "authorizationStateWaitRegistration" || t == "authorizationStateWaitEmailAddress" ||
               t == "authorizationStateWaitEmailCode" || t == "authorizationStateWaitOtherDeviceConfirmation") {
      std::cout << "[" << a.name << "] Этот шаг входа (" << t << ") не поддерживается. Завершите вход в официальном приложении.\n";
    }
  }

  void authInput(Account &a, const std::string &line) {
    int p = a.pending; a.pending = 0;
    Account *ap = &a;
    Json r;
    if (p == 1) { r = jO("setAuthenticationPhoneNumber"); r["phone_number"] = jS(line); }
    else if (p == 2) { r = jO("checkAuthenticationCode"); r["code"] = jS(line); }
    else { r = jO("checkAuthenticationPassword"); r["password"] = jS(line); }
    rq(a, r, [this, ap](const Json &x) {
      if (x.type() == "error") { std::cout << "⚠ " << x["message"].str() << "\n"; prompt(*ap); }
    }, true);
  }

  // ---------- загрузка и список чатов ----------
  void loadAll(Account &a) {
    Account *ap = &a;
    Json r = jO("loadChats"); r["chat_list"] = jO("chatListMain"); r["limit"] = jN(200);
    rq(a, r, [this, ap](const Json &res) {
      if (res.type() == "error") {
        if (res["code"].i() == 404) {
          std::cout << "Загружено чатов: " << ap->order.size() << "\n\n";
          listChats(*ap, "", false);
          std::cout << "\nОткройте чат: /open <номер|название>, затем пишите текст — он отправится. /help — все команды.\n";
        } else std::cout << "⚠ " << res["message"].str() << "\n";
      } else loadAll(*ap);
    }, true);
  }

  static const char *icon(const Json &chat) {
    std::string t = chat["type"].type();
    if (t == "chatTypePrivate") return "👤";
    if (t == "chatTypeSecret") return "🔒";
    if (t == "chatTypeBasicGroup") return "👥";
    if (t == "chatTypeSupergroup") return chat["type"]["is_channel"].flag() ? "📢" : "👥";
    return "💬";
  }

  void listChats(Account &a, const std::string &filter, bool onlyUnread) {
    std::vector<std::pair<ll, ll>> v;  // (order, id)
    std::string f = ulower(filter);
    for (auto &kv : a.order) {
      const Json &c = a.chat(kv.first);
      if (onlyUnread && c["unread_count"].i() == 0 && !c["is_marked_as_unread"].flag()) continue;
      if (!f.empty() && ulower(c["title"].str()).find(f) == std::string::npos) continue;
      v.push_back({kv.second, kv.first});
    }
    std::sort(v.begin(), v.end(), [](auto &x, auto &y) { return x.first > y.first; });
    a.listing.clear();
    int n = 0;
    for (auto &p : v) {
      const Json &c = a.chat(p.second);
      a.listing.push_back(p.second);
      ll unread = c["unread_count"].i();
      std::cout << (++n < 10 ? "  " : n < 100 ? " " : "") << n << ". " << icon(c) << " " << c["title"].str();
      if (unread > 0) std::cout << "  (" << unread << ")";
      std::string last = contentText(c["last_message"]["content"]);
      if (!last.empty()) std::cout << "  — " << clip(last, 40);
      std::cout << "\n";
    }
    if (n == 0) std::cout << "(ничего не найдено)\n";
  }

  ll resolve(Account &a, const std::string &q) {
    if (isNumber(q)) {
      ll v = std::stoll(q);
      if (v > 0 && v <= (ll)a.listing.size()) return a.listing[v - 1];
      if (a.chats.count(v)) return v;
      return 0;
    }
    std::string f = ulower(q);
    std::vector<std::pair<ll, ll>> v;
    for (auto &kv : a.order) v.push_back({kv.second, kv.first});
    std::sort(v.begin(), v.end(), [](auto &x, auto &y) { return x.first > y.first; });
    for (auto &p : v) if (ulower(a.chat(p.second)["title"].str()).find(f) != std::string::npos) return p.second;
    return 0;
  }

  // ---------- сообщения ----------
  std::string userName(Account &a, ll id) {
    auto it = a.users.find(id);
    if (it == a.users.end()) {
      if (!a.asked.count(id)) {
        a.asked.insert(id);
        Json r = jO("getUser"); r["user_id"] = jN(id);
        Account *ap = &a;
        rq(a, r, [ap](const Json &u) { ap->users[u["id"].i()] = u; });
      }
      return "user" + std::to_string(id);
    }
    std::string n = it->second["first_name"].str();
    std::string l = it->second["last_name"].str();
    if (!l.empty()) n += " " + l;
    return n.empty() ? "user" + std::to_string(id) : n;
  }

  std::string senderName(Account &a, const Json &m) {
    const Json &s = m["sender_id"];
    if (s.type() == "messageSenderUser") return userName(a, s["user_id"].i());
    if (s.type() == "messageSenderChat") return a.chat(s["chat_id"].i())["title"].str();
    if (m["sender_user_id"].i()) return userName(a, m["sender_user_id"].i());  // старые версии
    return "?";
  }

  std::string fmtMsg(Account &a, const Json &m) {
    ll d = m["date"].i();
    bool old = (ll)std::time(nullptr) - d > 86400;
    std::string out = "[" + fmtTime(d, old) + "] " + (m["is_outgoing"].flag() ? "Вы" : senderName(a, m)) + ": " + contentText(m["content"]);
    ll rep = m["reply_to"]["message_id"].i();
    if (!rep) rep = m["reply_to_message_id"].i();
    if (rep) out += "  ↪#" + std::to_string(rep);
    return out + "   #" + std::to_string(m["id"].i());
  }

  void history(Account &a, ll chat, int n, std::function<void(std::vector<Json>)> done) {
    auto acc = std::make_shared<std::vector<Json>>();
    auto step = std::make_shared<std::function<void(ll)>>();
    std::weak_ptr<std::function<void(ll)>> w = step;
    Account *ap = &a;
    *step = [=](ll from) {
      Json r = jO("getChatHistory");
      r["chat_id"] = jN(chat); r["from_message_id"] = jN(from); r["offset"] = jN(0);
      r["limit"] = jN(std::min<int>(100, n - (int)acc->size())); r["only_local"] = jB(false);
      auto self = w.lock();
      rq(*ap, r, [=](const Json &res) {
        auto &ms = res["messages"].arr();
        for (auto &m : ms) acc->push_back(m);
        if (ms.empty() || (int)acc->size() >= n) done(*acc);
        else (*self)(acc->back()["id"].i());
      });
    };
    (*step)(0);
  }

  void markRead(Account &a, ll chat) {
    const Json &lm = a.chat(chat)["last_message"];
    if (!lm.isObj()) return;
    Json r = jO("viewMessages");
    r["chat_id"] = jN(chat);
    Json ids = jA(); ids.a.push_back(jN(lm["id"].i()));
    r["message_ids"] = ids; r["force_read"] = jB(true);
    rq(a, r);
  }

  void openChat(Account &a, ll id, int n = 20) {
    a.cur = id;
    std::cout << "\n━━━ " << icon(a.chat(id)) << " " << a.chat(id)["title"].str() << " ━━━\n";
    Json o = jO("openChat"); o["chat_id"] = jN(id); rq(a, o);
    Account *ap = &a;
    history(a, id, n, [this, ap, id](std::vector<Json> ms) {
      std::reverse(ms.begin(), ms.end());
      for (auto &m : ms) std::cout << fmtMsg(*ap, m) << "\n";
      if (ms.empty()) std::cout << "(сообщений нет)\n";
      markRead(*ap, id);
    });
  }

  void sendContent(Account &a, ll chat, Json content, ll replyTo = 0, ll sched = 0) {
    Json r = jO("sendMessage");
    r["chat_id"] = jN(chat);
    if (replyTo) {
      Json rt = jO("inputMessageReplyToMessage"); rt["message_id"] = jN(replyTo);
      r["reply_to"] = rt; r["reply_to_message_id"] = jN(replyTo);  // новые и старые версии
    }
    if (sched) {
      Json o = jO("messageSendOptions"); Json st = jO("messageSchedulingStateSendAtDate");
      st["send_date"] = jN(sched); o["scheduling_state"] = st; r["options"] = o;
    }
    r["input_message_content"] = content;
    rq(a, r);
    a.outCount++;
  }

  static Json textContent(const std::string &text) {
    Json c = jO("inputMessageText"); Json ft = jO("formattedText");
    ft["text"] = jS(text); c["text"] = ft;
    return c;
  }
  static Json fileContent(const std::string &type, const std::string &field, const std::string &path, const std::string &caption) {
    Json c = jO(type); Json f = jO("inputFileLocal"); f["path"] = jS(path);
    c[field] = f;
    Json ft = jO("formattedText"); ft["text"] = jS(caption); c["caption"] = ft;
    return c;
  }

  // ---------- апдейты ----------
  void setPos(Account &a, ll id, const Json &p) {
    if (p["list"].type() != "chatListMain") return;
    ll ord = p["order"].i();
    if (ord == 0) a.order.erase(id); else a.order[id] = ord;
  }

  void onUpdate(Account &a, const Json &u) {
    std::string t = u.type();
    if (t == "updateAuthorizationState") return onAuth(a, u["authorization_state"]);
    if (t == "updateNewChat") {
      const Json &c = u["chat"]; ll id = c["id"].i();
      a.chats[id] = c;
      for (auto &p : c["positions"].arr()) setPos(a, id, p);
    } else if (t == "updateChatTitle") {
      auto it = a.chats.find(u["chat_id"].i()); if (it != a.chats.end()) it->second["title"] = u["title"];
    } else if (t == "updateChatLastMessage") {
      ll id = u["chat_id"].i();
      auto it = a.chats.find(id);
      if (it != a.chats.end()) it->second["last_message"] = u["last_message"];
      for (auto &p : u["positions"].arr()) setPos(a, id, p);
    } else if (t == "updateChatPosition") {
      setPos(a, u["chat_id"].i(), u["position"]);
    } else if (t == "updateChatReadInbox") {
      auto it = a.chats.find(u["chat_id"].i()); if (it != a.chats.end()) it->second["unread_count"] = u["unread_count"];
    } else if (t == "updateChatNotificationSettings") {
      auto it = a.chats.find(u["chat_id"].i()); if (it != a.chats.end()) it->second["notification_settings"] = u["notification_settings"];
    } else if (t == "updateUser") {
      a.users[u["user"]["id"].i()] = u["user"];
    } else if (t == "updateNewMessage") {
      onMessage(a, u["message"]);
    } else if (t == "updateMessageSendFailed") {
      std::cout << "⚠ Не отправлено: " << u["error_message"].str() << u["error"]["message"].str() << "\n";
    } else if (t == "updateChatAction") {
      if (u["chat_id"].i() == a.cur && u["action"].type() == "chatActionTyping") {
        ll uid = u["sender_id"]["user_id"].i(); if (!uid) uid = u["user_id"].i();
        if (uid && uid != a.meId) std::cout << "  ✎ " << userName(a, uid) << " печатает...\n";
      }
    }
  }

  void onMessage(Account &a, const Json &m) {
    ll chat = m["chat_id"].i();
    bool out = m["is_outgoing"].flag();
    if (out) return;
    a.inCount[chat]++;
    std::string text = contentText(m["content"]);
    std::string title = a.chat(chat)["title"].str();
    bool isCur = (chat == a.cur);

    if (isCur) { std::cout << fmtMsg(a, m) << "\n"; markRead(a, chat); }
    else if (!a.quiet) std::cout << "🔔 [" << a.name << "] " << title << " — " << senderName(a, m) << ": " << clip(text, 80) << "\n";

    // СВОЯ ФУНКЦИЯ: слова-триггеры
    std::string low = ulower(text);
    for (auto &w : a.watch)
      if (low.find(w) != std::string::npos) std::cout << "⚠️  [watch:" << w << "] " << title << ": " << clip(text, 100) << "\n";

    // СВОЯ ФУНКЦИЯ: автоответчик (только личные чаты, не чаще раза в 10 минут, не ботам)
    if (!a.autoreply.empty() && a.chat(chat)["type"].type() == "chatTypePrivate") {
      ll uid = a.chat(chat)["type"]["user_id"].i();
      bool bot = a.users.count(uid) && a.users[uid]["type"].type() == "userTypeBot";
      time_t now = std::time(nullptr);
      if (!bot && uid != a.meId && (!a.replied.count(chat) || now - a.replied[chat] > 600)) {
        a.replied[chat] = now;
        sendContent(a, chat, textContent(a.autoreply));
      }
    }
  }

  // ---------- ввод ----------
  void drain() {
    std::deque<std::string> ls;
    { std::lock_guard<std::mutex> lk(mu_); ls.swap(lines_); }
    for (auto &l : ls) handleLine(l);
  }

  void handleLine(const std::string &line) {
    if (line.empty()) return;
    for (auto &kv : accounts_)
      if (kv.second.pending) {
        if (line == "/quit") { quit(); return; }
        authInput(kv.second, line);
        return;
      }
    std::string cmd, rest;
    if (line[0] == '/') {
      splitFirst(line, cmd, rest);
      if (cmd == "/help") return help();
      if (cmd == "/quit") return quit();
      if (cmd == "/add") { if (rest.empty()) std::cout << "/add <имя>\n"; else addAccount(rest); return; }
      if (cmd == "/accounts") { for (auto &kv : accounts_) std::cout << (kv.second.name == active_ ? "* " : "  ") << kv.second.name << (kv.second.ready ? "" : " (не авторизован)") << "\n"; return; }
      if (cmd == "/use") { for (auto &kv : accounts_) if (kv.second.name == rest) { active_ = rest; std::cout << "Активный аккаунт: " << rest << "\n"; return; } std::cout << "Нет такого аккаунта\n"; return; }
    }
    Account *a = activeAcc();
    if (!a || !a->ready) { std::cout << "Сначала завершите вход.\n"; return; }
    if (line[0] != '/') {
      if (!a->cur) { std::cout << "Сначала откройте чат: /open <номер|название>\n"; return; }
      sendContent(*a, a->cur, textContent(line));
      return;
    }
    command(*a, cmd, rest);
  }

  void quit() {
    for (auto &kv : accounts_) td_send(kv.first, "{\"@type\":\"close\"}");
    if (accounts_.empty()) running_ = false;
  }

  void help() {
    std::cout <<
      "\n── Навигация ──\n"
      "/chats [фильтр]       все чаты (с фильтром по названию)\n"
      "/unread               только чаты с непрочитанными\n"
      "/open <№|название|id> открыть чат (дальше обычный текст = отправка)\n"
      "/history [N]          последние N сообщений (по умолч. 30)\n"
      "/close                закрыть текущий чат\n"
      "── Сообщения ──\n"
      "/reply <id> <текст>   ответить        /edit <id> <текст>  изменить\n"
      "/del <id>             удалить у всех  /fwd <id> <чат>     переслать\n"
      "/copy <id> <чат>      копия без «переслано»\n"
      "/photo <путь> [подпись]  /file <путь> [подпись]  /dice [эмодзи]\n"
      "/dl <id>              скачать вложение\n"
      "/react <id> <эмодзи>  реакция         /typing  «печатает...»\n"
      "/pin <id> /unpin <id> закрепить / открепить\n"
      "/search <текст>       поиск в чате    /gsearch <текст>    поиск везде\n"
      "── Чаты и люди ──\n"
      "/info  /me  /contacts  /sessions\n"
      "/mute [часы|off]  /archive  /unarchive  /leave\n"
      "/join <ссылка>    /newgroup <название> <id1,id2>  /secret <user_id>\n"
      "/markall              прочитать всё\n"
      "── Аккаунты ──\n"
      "/add <имя>  /accounts  /use <имя>  /logout  /quit\n"
      "── Свои функции Multigram ──\n"
      "/export [N]           сохранить чат в .txt\n"
      "/schedule <мин> <текст>  отложенная отправка в текущий чат\n"
      "/autoreply <текст|off>   автоответчик в личках\n"
      "/watch <слово> /unwatch <слово>  оповещение по ключевому слову во всех чатах\n"
      "/quiet on|off         скрыть/показать уведомления из других чатов\n"
      "/stats                статистика сессии\n\n";
  }

  void need(Account &a, bool &ok) { ok = a.cur != 0; if (!ok) std::cout << "Сначала откройте чат: /open\n"; }

  void command(Account &a, const std::string &cmd, const std::string &rest) {
    Account *ap = &a;
    bool ok = true;

    if (cmd == "/chats") return listChats(a, rest, false);
    if (cmd == "/unread") return listChats(a, "", true);
    if (cmd == "/open") {
      ll id = resolve(a, rest);
      if (!id) { std::cout << "Чат не найден\n"; return; }
      return openChat(a, id);
    }
    if (cmd == "/close") {
      if (a.cur) { Json r = jO("closeChat"); r["chat_id"] = jN(a.cur); rq(a, r); }
      a.cur = 0; std::cout << "Чат закрыт\n"; return;
    }
    if (cmd == "/me") {
      return rq(a, jO("getMe"), [](const Json &u) {
        std::string un = u["username"].str();
        if (un.empty()) for (auto &x : u["usernames"]["active_usernames"].arr()) { un = x.str(); break; }
        std::cout << "Я: " << u["first_name"].str() << " " << u["last_name"].str()
                  << (un.empty() ? "" : "  @" + un) << "  +" << u["phone_number"].str() << "  id " << u["id"].i() << "\n";
      });
    }
    if (cmd == "/contacts") {
      return rq(a, jO("getContacts"), [this, ap](const Json &r) {
        for (auto &id : r["user_ids"].arr()) {
          Json q = jO("getUser"); q["user_id"] = jN(id.i());
          rq(*ap, q, [ap](const Json &u) {
            ap->users[u["id"].i()] = u;
            std::cout << "  " << u["first_name"].str() << " " << u["last_name"].str() << "  +" << u["phone_number"].str() << "  id " << u["id"].i() << "\n";
          });
        }
      });
    }
    if (cmd == "/sessions") {
      return rq(a, jO("getActiveSessions"), [](const Json &r) {
        for (auto &s : r["sessions"].arr())
          std::cout << (s["is_current"].flag() ? "* " : "  ") << s["application_name"].str() << " / " << s["device_model"].str()
                    << " / " << s["platform"].str() << " " << s["system_version"].str() << " / " << s["country"].str()
                    << " / " << fmtTime(s["last_active_date"].i(), true) << "\n";
      });
    }
    if (cmd == "/gsearch") {
      Json r = jO("searchMessages"); r["query"] = jS(rest); r["limit"] = jN(20);
      r["offset"] = jS(""); r["offset_date"] = jN(0); r["offset_chat_id"] = jN(0); r["offset_message_id"] = jN(0);
      r["chat_list"] = jO("chatListMain");
      return rq(a, r, [this, ap](const Json &res) {
        for (auto &m : res["messages"].arr())
          std::cout << "  " << ap->chat(m["chat_id"].i())["title"].str() << " | " << fmtMsg(*ap, m) << "\n";
        if (res["messages"].arr().empty()) std::cout << "(ничего)\n";
      });
    }
    if (cmd == "/join") { Json r = jO("joinChatByInviteLink"); r["invite_link"] = jS(rest); return rq(a, r, [](const Json &) { std::cout << "Готово\n"; }); }
    if (cmd == "/secret") { Json r = jO("createNewSecretChat"); r["user_id"] = jN(std::atoll(rest.c_str())); return rq(a, r, [](const Json &) { std::cout << "Секретный чат создан\n"; }); }
    if (cmd == "/newgroup") {
      std::string title, ids; splitFirst(rest, title, ids);
      Json r = jO("createNewBasicGroupChat"); r["title"] = jS(title);
      Json arr = jA(); std::stringstream ss(ids); std::string tok;
      while (std::getline(ss, tok, ',')) if (!tok.empty()) arr.a.push_back(jN(std::atoll(tok.c_str())));
      r["user_ids"] = arr;
      return rq(a, r, [](const Json &) { std::cout << "Группа создана\n"; });
    }
    if (cmd == "/markall") {
      int n = 0;
      for (auto &kv : a.order) if (a.chat(kv.first)["unread_count"].i() > 0) { markRead(a, kv.first); n++; }
      std::cout << "Прочитано чатов: " << n << "\n"; return;
    }
    if (cmd == "/stats") {
      ll unread = 0; for (auto &kv : a.order) unread += a.chat(kv.first)["unread_count"].i();
      std::vector<std::pair<int, ll>> top; for (auto &kv : a.inCount) top.push_back({kv.second, kv.first});
      std::sort(top.rbegin(), top.rend());
      std::cout << "Чатов: " << a.order.size() << ", непрочитанных: " << unread << ", отправлено за сессию: " << a.outCount << "\nСамые активные за сессию:\n";
      for (size_t i = 0; i < top.size() && i < 5; i++) std::cout << "  " << a.chat(top[i].second)["title"].str() << " — " << top[i].first << "\n";
      return;
    }
    if (cmd == "/autoreply") { a.autoreply = (rest == "off") ? "" : rest; std::cout << (a.autoreply.empty() ? "Автоответчик выключен\n" : "Автоответчик включён\n"); return; }
    if (cmd == "/watch") { a.watch.insert(ulower(rest)); std::cout << "Слежу за: " << rest << "\n"; return; }
    if (cmd == "/unwatch") { a.watch.erase(ulower(rest)); std::cout << "Больше не слежу: " << rest << "\n"; return; }
    if (cmd == "/quiet") { a.quiet = (rest == "on"); std::cout << (a.quiet ? "Уведомления скрыты\n" : "Уведомления включены\n"); return; }
    if (cmd == "/logout") return rq(a, jO("logOut"));

    // ---- команды, требующие открытого чата ----
    need(a, ok); if (!ok) return;
    ll chat = a.cur;
    std::string first, tail; splitFirst(rest, first, tail);
    ll mid = std::atoll(first.c_str());

    if (cmd == "/history") { int n = rest.empty() ? 30 : std::max(1, std::atoi(rest.c_str())); return openChat(a, chat, n); }
    if (cmd == "/reply") return sendContent(a, chat, textContent(tail), mid);
    if (cmd == "/edit") {
      Json r = jO("editMessageText"); r["chat_id"] = jN(chat); r["message_id"] = jN(mid); r["input_message_content"] = textContent(tail);
      return rq(a, r);
    }
    if (cmd == "/del") {
      Json r = jO("deleteMessages"); r["chat_id"] = jN(chat); Json ids = jA(); ids.a.push_back(jN(mid));
      r["message_ids"] = ids; r["revoke"] = jB(true); return rq(a, r);
    }
    if (cmd == "/fwd" || cmd == "/copy") {
      ll to = resolve(a, tail);
      if (!to) { std::cout << "Чат назначения не найден\n"; return; }
      Json r = jO("forwardMessages"); r["chat_id"] = jN(to); r["from_chat_id"] = jN(chat);
      Json ids = jA(); ids.a.push_back(jN(mid)); r["message_ids"] = ids; r["send_copy"] = jB(cmd == "/copy");
      return rq(a, r, [](const Json &) { std::cout << "Готово\n"; });
    }
    if (cmd == "/photo") return sendContent(a, chat, fileContent("inputMessagePhoto", "photo", first, tail));
    if (cmd == "/file") return sendContent(a, chat, fileContent("inputMessageDocument", "document", first, tail));
    if (cmd == "/dice") { Json c = jO("inputMessageDice"); c["emoji"] = jS(rest.empty() ? "🎲" : rest); return sendContent(a, chat, c); }
    if (cmd == "/typing") { Json r = jO("sendChatAction"); r["chat_id"] = jN(chat); r["action"] = jO("chatActionTyping"); return rq(a, r); }
    if (cmd == "/react") {
      Json r = jO("addMessageReaction"); r["chat_id"] = jN(chat); r["message_id"] = jN(mid);
      Json rt = jO("reactionTypeEmoji"); rt["emoji"] = jS(tail); r["reaction_type"] = rt;
      r["is_big"] = jB(false); r["update_recent_reactions"] = jB(true); return rq(a, r);
    }
    if (cmd == "/pin") { Json r = jO("pinChatMessage"); r["chat_id"] = jN(chat); r["message_id"] = jN(mid); r["disable_notification"] = jB(false); r["only_for_self"] = jB(false); return rq(a, r); }
    if (cmd == "/unpin") { Json r = jO("unpinChatMessage"); r["chat_id"] = jN(chat); r["message_id"] = jN(mid); return rq(a, r); }
    if (cmd == "/dl") {
      Json r = jO("getMessage"); r["chat_id"] = jN(chat); r["message_id"] = jN(mid);
      return rq(a, r, [this, ap](const Json &m) {
        ll fid = fileIdOf(m["content"]);
        if (!fid) { std::cout << "В сообщении нет вложения\n"; return; }
        Json d = jO("downloadFile"); d["file_id"] = jN(fid); d["priority"] = jN(1); d["offset"] = jN(0); d["limit"] = jN(0); d["synchronous"] = jB(true);
        std::cout << "Скачиваю...\n";
        rq(*ap, d, [](const Json &f) { std::cout << "Сохранено: " << f["local"]["path"].str() << "\n"; });
      });
    }
    if (cmd == "/search") {
      Json r = jO("searchChatMessages"); r["chat_id"] = jN(chat); r["query"] = jS(rest); r["from_message_id"] = jN(0);
      r["offset"] = jN(0); r["limit"] = jN(20); r["message_thread_id"] = jN(0);
      return rq(a, r, [this, ap](const Json &res) {
        for (auto &m : res["messages"].arr()) std::cout << "  " << fmtMsg(*ap, m) << "\n";
        if (res["messages"].arr().empty()) std::cout << "(ничего)\n";
      });
    }
    if (cmd == "/info") {
      const Json &c = a.chat(chat);
      std::cout << icon(c) << " " << c["title"].str() << "\n  id: " << chat << "\n  тип: " << c["type"].type()
                << "\n  непрочитанных: " << c["unread_count"].i() << "\n"; return;
    }
    if (cmd == "/mute") {
      Json ns = a.chat(chat)["notification_settings"];
      ns["use_default_mute_for"] = jB(false);
      ns["mute_for"] = jN(rest == "off" ? 0 : (rest.empty() ? 8760 : std::atoi(rest.c_str())) * 3600LL);
      Json r = jO("setChatNotificationSettings"); r["chat_id"] = jN(chat); r["notification_settings"] = ns;
      return rq(a, r, [rest](const Json &) { std::cout << (rest == "off" ? "Звук включён\n" : "Чат заглушён\n"); });
    }
    if (cmd == "/archive" || cmd == "/unarchive") {
      Json r = jO("addChatToList"); r["chat_id"] = jN(chat); r["chat_list"] = jO(cmd == "/archive" ? "chatListArchive" : "chatListMain");
      return rq(a, r, [](const Json &) { std::cout << "Готово\n"; });
    }
    if (cmd == "/leave") { Json r = jO("leaveChat"); r["chat_id"] = jN(chat); a.cur = 0; return rq(a, r, [](const Json &) { std::cout << "Вы покинули чат\n"; }); }

    // ---- свои функции ----
    if (cmd == "/schedule") {
      int mins = std::atoi(first.c_str());
      if (mins <= 0 || tail.empty()) { std::cout << "/schedule <минуты> <текст>\n"; return; }
      sendContent(a, chat, textContent(tail), 0, (ll)std::time(nullptr) + mins * 60LL);
      std::cout << "Сообщение будет отправлено через " << mins << " мин.\n"; return;
    }
    if (cmd == "/export") {
      int n = rest.empty() ? 500 : std::max(1, std::atoi(rest.c_str()));
      std::cout << "Экспорт...\n";
      return history(a, chat, n, [this, ap, chat](std::vector<Json> ms) {
        std::reverse(ms.begin(), ms.end());
        std::string fn = "export_" + std::to_string(chat) + ".txt";
        std::ofstream f(fn);
        f << ap->chat(chat)["title"].str() << "\n\n";
        for (auto &m : ms) f << fmtMsg(*ap, m) << "\n";
        std::cout << "Сохранено " << ms.size() << " сообщений в " << fn << "\n";
      });
    }
    std::cout << "Неизвестная команда. /help\n";
  }
};

int main() {
  App app;
  app.run();
  return 0;
}
