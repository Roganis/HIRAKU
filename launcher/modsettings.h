// SPDX-License-Identifier: GPL-3.0-or-later
// A mod's settings, the launcher's side (docs/MODS.md, "Hooks, settings and actions"): its
// [[setting]]s and [[action]]s read from its mod.toml by the loader's own reader
// (runtime/host/modsettings.h), their values from the file the game keeps them in
// (cfg::modSettingsFile), each shown as a tick box (0/1), a list (named values) or a number, and
// written back with the file's other lines (the actions' bindings, a setting the mod no longer has)
// kept. No widgets here: the panel (modsettingsdialog.h) shows it, the tests check it.
#pragma once

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QSaveFile>
#include <QString>
#include <QStringList>

#include <stdexcept>
#include <vector>

#include "host/modsettings.h"

class ModSettings {
    Q_DECLARE_TR_FUNCTIONS(ModSettings)   // its texts' context in the catalogues (launcher/language.h)
public:
    enum class Kind { tick, list, number, text };
    struct Row {
        hk::modsettings::Setting setting;
        Kind kind = Kind::number;
        int64_t value = 0;   // as it is now (kept, else the mod's default)
        std::string text;    // ... a text setting's (kind = "text")
    };

    // The mod in `modDir` and its settings file. false (why in err): the mod.toml can't be read as
    // the game would read it; a mod without one has no settings (true, no rows)
    bool load(const QString &modDir, const QString &settingsFile, QString *err = nullptr) {
        m_rows.clear();
        m_actions.clear();
        m_file = settingsFile;
        m_text.clear();
        QFile toml(modDir + "/mod.toml");
        if (toml.open(QIODevice::ReadOnly)) {
            try {
                const hk::modsettings::Defs d =
                    hk::modsettings::read(toml.readAll().toStdString(), (QFileInfo(modDir).fileName() + "/mod.toml").toStdString());
                for (const hk::modsettings::Setting &s : d.settings) {
                    Row r;
                    r.setting = s;
                    r.kind = s.text ? Kind::text : !s.choices.empty() ? Kind::list : s.tick() ? Kind::tick : Kind::number;
                    r.value = s.dflt;
                    r.text = s.text_dflt;
                    m_rows.push_back(std::move(r));
                }
                m_actions = d.actions;
                m_messages = d.messages;
                m_needs = d.needs;
            } catch (const std::exception &e) {
                if (err) *err = QString::fromStdString(e.what());
                return false;
            }
        }
        QFile kept(settingsFile);
        if (kept.open(QIODevice::ReadOnly)) m_text = kept.readAll().toStdString();
        const auto kv = hk::modsettings::values(m_text);
        for (Row &r : m_rows) {
            int64_t v;
            if (r.kind == Kind::text) {   // (as kept, where the setting still takes it)
                if (auto it = kv.find(r.setting.name); it != kv.end()) {
                    std::string t = it->second, why;
                    if (hk::modsettings::text_value(r.setting, t, why)) r.text = t;
                }
                continue;
            }
            if (auto it = kv.find(r.setting.name); it != kv.end() && hk::modsettings::value_of(r.setting, it->second, v))
                r.value = std::clamp(v, r.setting.min, r.setting.max);   // (the game takes it so)
        }
        for (hk::modsettings::Action &a : m_actions)
            if (auto it = kv.find("action." + a.name); it != kv.end() && !it->second.empty()) a.binding = it->second;
        return true;
    }

    const std::vector<Row> &rows() const { return m_rows; }
    bool empty() const { return m_rows.empty(); }
    // a value set (clamped to the setting's ends)
    void set(size_t i, int64_t v) {
        if (i < m_rows.size()) m_rows[i].value = std::clamp(v, m_rows[i].setting.min, m_rows[i].setting.max);
    }
    // a text setting's line; false (why in err, in English): the setting doesn't take it
    bool set_text(size_t i, const QString &v, QString *err = nullptr) {
        if (i >= m_rows.size() || m_rows[i].kind != Kind::text) return false;
        std::string t = v.toStdString(), why;
        if (!hk::modsettings::text_value(m_rows[i].setting, t, why)) {
            if (err) *err = QString::fromStdString(why);
            return false;
        }
        m_rows[i].text = t;
        return true;
    }
    void defaults() {
        for (Row &r : m_rows) r.value = r.setting.dflt, r.text = r.setting.text_dflt;
    }
    // the message sources it reads ([[messages]]: "twitch"), and whether its requires lists `cap`
    const std::vector<hk::modsettings::Messages> &messages() const { return m_messages; }
    bool needs(const char *cap) const { return std::find(m_needs.begin(), m_needs.end(), cap) != m_needs.end(); }
    // a message source is read with the values as they are now (its `when`, if it has one, holds)
    bool active(const hk::modsettings::Messages &m) const {
        if (m.when.empty()) return true;
        std::vector<hk::modsettings::Setting> defs;
        for (const Row &r : m_rows) defs.push_back(r.setting);
        size_t which;
        int64_t value;
        std::string why;
        return hk::modsettings::condition(defs, m.when, which, value, why) && which < m_rows.size() && m_rows[which].value == value;
    }
    // the local source's port now
    int64_t port(const hk::modsettings::Messages &m) const {
        for (const Row &r : m_rows)
            if (r.setting.name == m.port_setting) return r.value;
        return m.port;
    }
    // a message source's channel as the game will take it ("" none set)
    QString channel(const hk::modsettings::Messages &m) const {
        if (m.setting.empty()) return QString::fromStdString(m.channel);
        for (const Row &r : m_rows)
            if (r.setting.name == m.setting) return QString::fromStdString(r.text);
        return {};
    }
    static QString text_shown(const Row &r) {
        // TR: a text setting left empty
        const QString none = ModSettings::tr("(none)");

        return r.text.empty() ? none : "\"" + QString::fromStdString(r.text) + "\"";
    }
    static QString shown(const Row &r, int64_t v) {
        if (r.kind == Kind::text) return text_shown(r);
        if (r.kind == Kind::tick) return v ? ModSettings::tr("on") : ModSettings::tr("off");   // TR: a tick box setting's value
        return QString::fromStdString(hk::modsettings::shown(r.setting, v));
    }
    // "Backing track timing: PS2, Lane cover: 120" (for the mod's row)
    QString summary() const {
        QStringList parts;
        // TR: %1 is a setting's name (the mod author's), %2 its value; shown in a list joined by ", "
        for (const Row &r : m_rows) parts << ModSettings::tr("%1: %2").arg(QString::fromStdString(r.setting.label), shown(r, r.value));
        return parts.join(", ");
    }
    // the actions' keys, read-only: "Keypad 8: later (Judging (ms) up by 5)"
    QStringList bindings() const {
        QStringList out;
        for (const hk::modsettings::Action &a : m_actions) {
            QString key = QString::fromStdString(a.binding);
            if (key.startsWith("key:")) key = key.mid(4);
            QString does = QString::fromStdString(a.what);
            for (const Row &r : m_rows)
                if (r.setting.name == a.setting) {
                    const QString label = QString::fromStdString(r.setting.label);
                    const bool up = a.what == "up", by = r.setting.step != 1;
                    const QString step = QString::number(r.setting.step);
                    // TR: an action that switches a setting: %1 the setting's name, %2 and %3 its two values
                    if (a.what == "toggle") does = ModSettings::tr("%1, %2 / %3").arg(label, shown(r, r.setting.min), shown(r, r.setting.max));
                    // TR: an action that raises or lowers a setting: %1 the setting's name, %2 the step
                    else if (by) does = up ? ModSettings::tr("%1 up by %2").arg(label, step) : ModSettings::tr("%1 down by %2").arg(label, step);
                    // TR: an action that raises or lowers a setting by one: %1 the setting's name
                    else does = up ? ModSettings::tr("%1 up").arg(label) : ModSettings::tr("%1 down").arg(label);
                }
            // TR: a key while playing: %1 the key, %2 the action's name (the mod author's), %3 what it does
            out << ModSettings::tr("%1: %2 (%3)").arg(key, QString::fromStdString(a.label), does);
        }
        return out;
    }
    // the settings file's text with the values as they are now
    std::string written() const {
        std::vector<std::pair<std::string, std::string>> set;
        for (const Row &r : m_rows) set.emplace_back(r.setting.name, r.kind == Kind::text ? r.text : std::to_string(r.value));
        return hk::modsettings::written(m_text, set);
    }
    bool save(QString *err = nullptr) {
        QDir().mkpath(QFileInfo(m_file).path());
        QSaveFile f(m_file);
        const std::string text = written();
        if (!f.open(QIODevice::WriteOnly) || f.write(text.data(), (qint64)text.size()) != (qint64)text.size() || !f.commit()) {
            if (err) *err = m_file + ": " + f.errorString();
            return false;
        }
        m_text = text;
        return true;
    }

private:
    std::vector<Row> m_rows;
    std::vector<hk::modsettings::Action> m_actions;
    std::vector<hk::modsettings::Messages> m_messages;
    std::vector<std::string> m_needs;
    QString m_file;
    std::string m_text;   // the file as read (its other lines are kept)
};
