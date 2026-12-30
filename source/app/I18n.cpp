#include <app/I18n.hpp>

#include <unordered_map>

#include <nlohmann/json.hpp>

#include <app/Files.hpp>

namespace pinx::i18n {
namespace {

using json = nlohmann::json;

std::unordered_map<std::string, std::string> g_strings;

void loadLang(const std::string &lang_code) {
    const std::string path = "romfs:/i18n/" + lang_code + "/portnx.json";
    const std::string raw  = pinx::app::ReadWhole(path);
    if (raw.empty()) return;

    const json j = json::parse(raw, nullptr, false);
    if (!j.is_object()) return;

    for (const auto &[section, vals] : j.items()) {
        if (!vals.is_object()) continue;
        for (const auto &[key, val] : vals.items()) {
            if (!val.is_string()) continue;
            g_strings[section + "." + key] = val.get<std::string>();
        }
    }
}

}

void Init(const std::string &lang_code) {
    g_strings.clear();
    loadLang("en-US");  // for what another one may lack
    if (lang_code == "pt-BR" || lang_code == "es")
        loadLang(lang_code);
}

const std::string &tr(const std::string &key) {
    auto it = g_strings.find(key);
    return (it != g_strings.end()) ? it->second : key;
}

std::string trf(const std::string &key, std::initializer_list<std::string> args) {
    std::string s = tr(key);
    std::size_t idx = 0;
    for (const auto &arg : args) {
        const std::string ph = "{" + std::to_string(idx++) + "}";
        std::size_t pos = 0;
        while ((pos = s.find(ph, pos)) != std::string::npos) {
            s.replace(pos, ph.size(), arg);
            pos += arg.size();
        }
    }
    return s;
}

}
