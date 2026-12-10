#pragma once
#include "Processing.h"

namespace qianzou::ai {
enum class Provider { anthropic, openai, gemini };
enum class Task { command, track, summary, email, pair };
struct Config {
    bool enabled = false;
    Provider provider = Provider::anthropic;
    String model = "claude-opus-5-5";
};
String providerName(Provider);
Config preferences(const Settings &);
bool savePreferences(const Settings &, const Config &);
bool storeKey(Provider, const String &);
String readKey(Provider);
bool sessionOnlyKeys();
class SessionKeys {
  public:
    void store(Provider p, const String &value) { keys.at(static_cast<size_t>(p)) = value; }
    String read(Provider p) const { return keys.at(static_cast<size_t>(p)); }
  private:
    std::array<String, 3> keys;
};
struct Request {
    Provider provider;
    Task task;
    String endpoint, body;
};
struct Reply {
    int status = 0;
    String body;
};
struct Answer {
    var data;
    String error;
};
using Transport = std::function<Reply(const Request &, const String &headers)>;
var facts(const Review &, const Session &, const var &state, const StringArray &selected, Task);
String pairCandidate(const Track &, const Review &);
std::optional<Request> build(const Config &, Task, const var &facts, const String &instruction, String &error);
Answer send(const Config &, const Request &, const String &key, bool consent, const Transport &);
Reply https(const Request &, const String &headers);
struct Edit {
    String track, parameter, label, unit, reason;
    double current = 0, value = 0;
    bool checked = false, valid = false;
};
std::vector<Edit> validate(const var &response, const Review &);
var applyChecked(const var &state, const Review &, const std::vector<Edit> &);
class EditHistory {
  public:
    void record(const var &before, const var &after) { entries.emplace_back(before.clone(), after.clone()); }
    bool undo(const std::function<bool(const var &, const var &)> &commit) {
        if (empty() || !commit(entries.back().second, entries.back().first))
            return false;
        entries.pop_back();
        return true;
    }
    bool empty() const { return entries.empty(); }
    void clear() { entries.clear(); }

  private:
    std::vector<std::pair<var, var>> entries;
};
StringArray ungrounded(const String &, const var &facts);
} // namespace qianzou::ai
