// SPDX-License-Identifier: GPL-3.0-or-later
#include "unlocksdialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSettings>
#include <QTextStream>
#include <QVBoxLayout>

#include <array>
#include <memory>

#include "config.h"
#include "eemall.h"
#include "pythonbox.h"

static QString gameFile(const QString &game, const QString &name) { return cfg::rootDir() + "/games/" + game + "/" + name; }

// The game's macros.txt, then each mod's that is on, in their order: the game numbers them so too
// (runtime/main.cpp)
static QStringList macroFiles(const QString &game) {
    QStringList files{gameFile(game, "macros.txt")};
    for (const QString &m : cfg::modsOn(game)) files << cfg::modPath(game, m) + "/macros.txt";
    return files;
}

bool UnlocksDialog::available(const QString &game) {
    if (QFileInfo::exists(gameFile(game, "unlocks.toml"))) return true;
    for (const QString &f : macroFiles(game))
        if (QFileInfo::exists(f)) return true;
    return false;
}

// The names, texts and `at` lines of the macros.txt files; the game itself reads the steps.
QList<UnlocksDialog::Macro> UnlocksDialog::macros(const QString &game) {
    QList<Macro> list;
    static const QRegularExpression line(R"re(^\s*(\w+)\s*(?:"([^"]*)"|(\S+))?)re");
    for (const QString &path : macroFiles(game)) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
        QTextStream in(&f);
        bool inside = false;
        while (!in.atEnd()) {
            auto m = line.match(in.readLine());
            if (!m.hasMatch()) continue;
            QString key = m.captured(1), arg = m.captured(2).isEmpty() ? m.captured(3) : m.captured(2);
            if (key == "macro") {
                list.push_back({arg, {}, false});
                inside = true;
            } else if (!inside) continue;
            else if (key == "end") inside = false;
            else if (key == "text") list.back().text = arg;
            else if (key == "at") list.back().atStart = true;
        }
    }
    return list;
}

QStringList UnlocksDialog::macroArguments(const QString &game) {
    QStringList on = cfg::settings().value("macros/" + game).toStringList(), a;
    for (const Macro &m : macros(game))
        if (m.atStart && on.contains(m.name)) a << "--macro" << m.name;
    return a;
}

void UnlocksDialog::addMacros(QVBoxLayout *v) {
    QList<Macro> list = macros(m_game);
    if (list.isEmpty()) return;
    auto *box = new QGroupBox(tr("Codes, typed for you"));
    auto *bv = new QVBoxLayout(box);
    auto *intro = new QLabel("<i>" + tr("In the game window, Ctrl+1 to Ctrl+9 type the codes below at the moment you press them "
                                     "(the window title shows it while it types). The codes last a credit, or until power-off; "
                                     "a code marked so can be typed at every start by itself.") + "</i>");
    intro->setWordWrap(true);
    bv->addWidget(intro);
    for (int i = 0; i < list.size(); i++) {
        const Macro &m = list[i];
        QString key = i < 9 ? QString("Ctrl+%1").arg(i + 1) : tr("(no key)");
        auto *name = new QLabel("<b>" + key + "</b>&nbsp;&nbsp;" + m.name.toHtmlEscaped());
        bv->addWidget(name);
        auto *t = new QLabel(m.text);
        t->setWordWrap(true);
        t->setContentsMargins(24, 0, 0, m.atStart ? 0 : 6);
        bv->addWidget(t);
        if (m.atStart) {
            auto *c = new QCheckBox(tr("Type it at every start"));
            c->setChecked(cfg::settings().value("macros/" + m_game).toStringList().contains(m.name));
            c->setContentsMargins(24, 0, 0, 6);
            connect(c, &QCheckBox::toggled, this, [game = m_game, n = m.name](bool on) {
                QStringList l = cfg::settings().value("macros/" + game).toStringList();
                l.removeAll(n);
                if (on) l << n;
                cfg::settings().setValue("macros/" + game, l);
            });
            bv->addWidget(c);
        }
    }
    v->addWidget(box);
}

// [[rivals]] (tools/unlock.py): a player chosen from the server's players of the game, and a tick box
// for each other player in each style (SP, DP), at most `max` a style; Apply writes the player's lists
void UnlocksDialog::addRivals(QVBoxLayout *v, const QJsonObject &r) {
    auto *box = new QGroupBox(r["title"].toString());
    auto *bv = new QVBoxLayout(box);
    auto *how = new QLabel("<i>" + r["how"].toString().toHtmlEscaped() + "</i>");
    how->setWordWrap(true);
    bv->addWidget(how);
    v->addWidget(box);
    const QJsonObject state = r["state"].toObject();
    const QJsonArray players = state["players"].toArray();
    if (r["state"].isNull() || players.isEmpty()) {
        auto *none = new QLabel(tr("No player yet: play a credit with a card first."));
        none->setWordWrap(true);
        bv->addWidget(none);
        return;
    }
    const int most = r["max"].toInt(6);
    auto *who = new QComboBox;
    // a player as the game shows it: the ID (1000-0001) and the name
    auto label = [](const QJsonObject &p) {
        const QString id = p["id"].toString();
        // TR: %1 is a player's ID number on the server, %2 the player's name in the game
        return tr("%1  %2").arg(id.size() == 8 ? id.left(4) + "-" + id.mid(4) : id, p["name"].toString());
    };
    for (const QJsonValue &pv : players) who->addItem(label(pv.toObject()), pv.toObject()["id"].toString());
    auto *whoRow = new QHBoxLayout;
    whoRow->addWidget(new QLabel(tr("Player:")));
    whoRow->addWidget(who, 1);
    bv->addLayout(whoRow);
    auto *grid = new QHBoxLayout;
    auto checks = std::make_shared<std::array<QList<QCheckBox *>, 2>>();
    for (int style = 0; style < 2; style++) {
        // TR: SP and DP are the game's own words for one player's side and both sides played by one player
        auto *col = new QGroupBox(style ? tr("DP rivals (up to %1)").arg(most) : tr("SP rivals (up to %1)").arg(most));
        auto *cv = new QVBoxLayout(col);
        for (const QJsonValue &pv : players) {
            const QJsonObject p = pv.toObject();
            auto *c = new QCheckBox(label(p));
            c->setProperty("rival", p["id"].toString());
            cv->addWidget(c);
            (*checks)[style] << c;
            connect(c, &QCheckBox::toggled, this, [c, checks, style, most](bool on) {
                int n = 0;
                for (QCheckBox *x : (*checks)[style]) n += x->isChecked();
                if (on && n > most) c->setChecked(false);   // (the game holds that many)
            });
        }
        grid->addWidget(col);
    }
    bv->addLayout(grid);
    // the boxes for the player chosen: its own hidden, its rivals ticked
    auto show = [who, checks, state] {
        const QString id = who->currentData().toString();
        const QJsonObject mine = state["rivals"].toObject()[id].toObject();
        for (int style = 0; style < 2; style++) {
            const QJsonArray chosen = mine[style ? "dp" : "sp"].toArray();
            for (QCheckBox *c : (*checks)[style]) {
                c->setVisible(c->property("rival").toString() != id);
                c->blockSignals(true);
                c->setChecked(chosen.contains(c->property("rival").toString()));
                c->blockSignals(false);
            }
        }
    };
    show();
    connect(who, &QComboBox::currentIndexChanged, this, show);
    auto *apply = new QPushButton(tr("Apply"));
    apply->setEnabled(!m_running);
    bv->addWidget(apply, 0, Qt::AlignRight);
    const QString rid = r["id"].toString();
    connect(apply, &QPushButton::clicked, this, [this, who, checks, rid] {
        const QString id = who->currentData().toString();
        QStringList lists[2];
        for (int style = 0; style < 2; style++)
            for (QCheckBox *c : (*checks)[style])
                if (c->isChecked() && c->property("rival").toString() != id) lists[style] << c->property("rival").toString();
        // (one server for all the saves: written once, through the save Play uses)
        QString e;
        run({rid + "=" + id + ":" + lists[0].join(",") + ":" + lists[1].join(",")}, &e, save());
        if (!e.isEmpty()) QMessageBox::warning(this, m_title, e);
        rebuild();
    });
}

UnlocksDialog::UnlocksDialog(const QString &game, const QString &title, bool running, QWidget *parent)
    : QDialog(parent), m_game(game), m_title(title), m_running(running) {
    setWindowTitle(tr("Unlocks: %1").arg(title));   // TR: %1 is the game's title
    resize(620, 560);
    auto *v = new QVBoxLayout(this);
    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto *inner = new QWidget;
    m_body = new QVBoxLayout(inner);
    scroll->setWidget(inner);
    v->addWidget(scroll, 1);
    auto *bb = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(bb);
    rebuild();
}

// With mods on, the game plays on a save of their own (cfg::saveDir), made from a copy of the clean
// game's at the first start with them: until then the clean one is the one they'll start from.
QString UnlocksDialog::save() const {
    const QString s = cfg::saveDir(m_game);
    return QFileInfo::exists(s) ? s : cfg::nvramDir(m_game);
}

// <game> and each <game>+<mod>+... beside it
QStringList UnlocksDialog::saves() const {
    const QFileInfo clean(cfg::nvramDir(m_game));
    QStringList l;
    for (const QFileInfo &d : QDir(clean.path()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        if (d.fileName() == m_game || d.fileName().startsWith(m_game + "+")) l << d.filePath();
    return l;
}

// An unlock goes to every save of the game, so it holds whichever mods are on (a save not made yet
// by the game is left: the mods' first start copies the clean one)
void UnlocksDialog::applyAll(const QStringList &extra) {
    QStringList errors;
    int done = 0;
    for (const QString &s : saves()) {
        QString e;
        run(extra, &e, s);
        if (!m_pythonFailed.isEmpty()) {   // (the same for every save: said once, with what to do)
            pystart::showBox(this, cfg::python(), m_pythonFailed);
            rebuild();
            return;
        }
        if (e.isEmpty()) ++done;
        else if (!e.contains("no save yet")) errors << QFileInfo(s).fileName() + ": " + e;
    }
    if (!done && errors.isEmpty()) errors << tr("No save yet: start the game once (with its first-boot setup), quit, then come back.");
    if (!errors.isEmpty()) QMessageBox::warning(this, m_title, errors.join("\n\n"));
    rebuild();
}

QJsonObject UnlocksDialog::run(const QStringList &extra, QString *err, const QString &nvram) {
    const QStringList py = cfg::python();
    if (py.isEmpty()) {
        *err = tr("tools/unlock.py needs Python 3 (python.org)");
        return {};
    }
    // the interpreter itself not starting (its folder incomplete): said in plain words, not as Python's dump
    m_pythonFailed = pystart::problem(py);
    if (!m_pythonFailed.isEmpty()) {
        *err = pystart::shortText();
        return {};
    }
    QProcess p;
    p.start(py[0], py.mid(1) + QStringList{cfg::rootDir() + "/tools/unlock.py", m_game, "--json", "--nvram", nvram} + extra);
    if (!p.waitForFinished(15000)) {
        *err = tr("tools/unlock.py did not answer (is Python 3 installed?)");
        return {};
    }
    QJsonObject o = QJsonDocument::fromJson(p.readAllStandardOutput()).object();
    if (o.isEmpty()) *err = QString::fromUtf8(p.readAllStandardError()).trimmed();
    else if (o.contains("error")) *err = o["error"].toString();
    if (o.isEmpty() && pystart::failedToStart(*err)) {
        m_pythonFailed = *err;
        *err = pystart::shortText();
    }
    return o;
}

void UnlocksDialog::rebuild() {
    if (m_content) m_content->deleteLater();
    m_content = new QWidget;
    auto *v = new QVBoxLayout(m_content);
    v->setContentsMargins(0, 0, 0, 0);
    m_body->insertWidget(0, m_content);
    QString err;
    QJsonObject st = QFileInfo::exists(gameFile(m_game, "unlocks.toml")) ? run({}, &err, save()) : QJsonObject{};
    const QStringList mods = cfg::modsOn(m_game);
    QString with;
    if (!mods.isEmpty())
        // TR: %1 is the names of the mods on, joined by ", "
        with = (save() == cfg::saveDir(m_game) ? tr("The one with the mods on now: %1.")
                                               : tr("The mods on now (%1) get a copy of it at their first start."))
                   .arg(mods.join(", ").toHtmlEscaped());
    if (const QStringList all = saves(); all.size() > 1) {
        QStringList names;
        for (const QString &s : all) names << QFileInfo(s).fileName().toHtmlEscaped();
        // TR: %1 is the saves' folder names, joined by ", "
        with += QString(with.isEmpty() ? "" : " ") + tr("Apply writes to all of the game's saves: %1.").arg(names.join(", "));
    }
    auto *where = new QLabel(tr("Save: <tt>%1</tt>").arg(save().toHtmlEscaped()));   // TR: %1 is the save folder's path
    where->setTextInteractionFlags(Qt::TextSelectableByMouse);
    where->setToolTip(save());
    where->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);   // a long path is cut, not the dialog widened
    v->addWidget(where);
    if (!with.isEmpty()) {
        auto *w = new QLabel(with);
        w->setWordWrap(true);
        v->addWidget(w);
    }
    if (!err.isEmpty() && !m_pythonFailed.isEmpty()) {
        v->addWidget(pystart::panel(cfg::python(), m_pythonFailed));
    } else if (!err.isEmpty()) {
        auto *e = new QLabel(err);
        e->setTextFormat(Qt::PlainText);   // (a traceback's "<module>" isn't a tag)
        e->setWordWrap(true);
        v->addWidget(e);
    }
    if (m_running && !st.isEmpty()) {
        auto *r = new QLabel(tr("<b>Stop the game first</b>: it writes its save back when it exits."));
        r->setWordWrap(true);
        v->addWidget(r);
    }
    for (const QJsonValue &uv : st["unlocks"].toArray()) {
        QJsonObject u = uv.toObject();
        if (u["kind"].toString() == "switches") {   // independent switches (pop'n 6): one checkbox each
            auto *box = new QGroupBox(u["title"].toString());
            auto *bv = new QVBoxLayout(box);
            QJsonObject cur = u["current"].toObject();
            QList<QPair<QString, QCheckBox *>> checks;
            for (const QJsonValue &sv : u["switch"].toArray()) {
                QJsonObject sw = sv.toObject();
                QString id = sw["id"].toString();
                auto *c = new QCheckBox(tr("%1   (code %2)").arg(sw["name"].toString(), sw["code"].toString()));
                c->setChecked(cur[id].toObject()["on"].toBool());
                c->setEnabled(!u["current"].isNull());
                bv->addWidget(c);
                auto *t = new QLabel(sw["text"].toString());
                t->setWordWrap(true);
                t->setContentsMargins(24, 0, 0, 6);
                bv->addWidget(t);
                checks.push_back({id, c});
            }
            if (u["current"].isNull()) {
                auto *none = new QLabel(tr("No save yet: start the game once (with its first-boot setup), quit, then come back."));
                none->setWordWrap(true);
                bv->addWidget(none);
            }
            // TR: follows the game's own instructions (English) in the same paragraph
            auto *how = new QLabel("<i>" + u["how"].toString().toHtmlEscaped() + " " + tr("Apply writes what the game writes then.") + "</i>");
            how->setWordWrap(true);
            bv->addWidget(how);
            auto *apply = new QPushButton(tr("Apply"));
            apply->setEnabled(!m_running && !u["current"].isNull());
            bv->addWidget(apply, 0, Qt::AlignRight);
            connect(apply, &QPushButton::clicked, this, [this, checks] {
                QStringList args;
                for (const auto &[id, c] : checks) args << id + "=" + (c->isChecked() ? "1" : "0");
                applyAll(args);
            });
            v->addWidget(box);
            continue;
        }
        auto *box = new QGroupBox(u["title"].toString());
        auto *bv = new QVBoxLayout(box);
        QJsonValue cur = u["current"];
        auto *combo = new QComboBox;
        QJsonArray levels = u["level"].toArray();
        for (const QJsonValue &lv : levels) {
            QJsonObject l = lv.toObject();
            QString code = l["code"].toString();
            // TR: %1 is a setting in the game's own words (English), %2 the code the game takes for it
            combo->addItem(code.isEmpty() ? l["name"].toString() : tr("%1   (code %2)").arg(l["name"].toString(), code), l["value"].toInt());
            combo->setItemData(combo->count() - 1, l["name"].toString(), Qt::UserRole + 1);   // (its name alone, for "Now:")
        }
        if (!cur.isNull()) combo->setCurrentIndex(std::max(0, combo->findData(cur.toInt())));
        auto *text = new QLabel;
        text->setWordWrap(true);
        auto showText = [text, levels, combo] {
            for (const QJsonValue &lv : levels)
                if (lv.toObject()["value"].toInt() == combo->currentData().toInt()) text->setText(lv.toObject()["text"].toString());
        };
        showText();
        connect(combo, &QComboBox::currentIndexChanged, this, showText);
        auto *now = new QLabel(cur.isNull() ? (u["kind"].toString() == "setting" ? tr("No server data yet: play a credit with a card first.")
                                                                                 : tr("No save yet: start the game once (with its first-boot setup), quit, then come back."))
                                            // TR: %1 is the setting the save has now
                                            : tr("Now: <b>%1</b>").arg(combo->itemData(combo->findData(cur.toInt()), Qt::UserRole + 1).toString().toHtmlEscaped()));
        now->setWordWrap(true);
        bv->addWidget(now);
        bv->addWidget(combo);
        bv->addWidget(text);
        // (a setting of the server inside HIRAKU, kind "setting": read at each call, from the next card;
        // or when the table's "applies" says, in the game's words as the rest of it)
        const bool server = u["kind"].toString() == "setting";
        const QString applies = u["applies"].toString();
        auto *how = new QLabel("<i>" + u["how"].toString().toHtmlEscaped() + " " +
                               (!applies.isEmpty() ? applies.toHtmlEscaped()
                                : server       ? tr("Apply writes it to the server inside HIRAKU: it counts from the next card read.")
                                               : tr("Apply writes what the game writes then.")) + "</i>");
        how->setWordWrap(true);
        bv->addWidget(how);
        auto *apply = new QPushButton(tr("Apply"));
        apply->setEnabled(!m_running && !cur.isNull());
        bv->addWidget(apply, 0, Qt::AlignRight);
        QString id = u["id"].toString();
        connect(apply, &QPushButton::clicked, this, [this, id, combo] {
            applyAll({id + "=" + QString::number(combo->currentData().toInt())});
        });
        v->addWidget(box);
    }
    for (const QJsonValue &pv : st["progress"].toArray()) {
        QJsonObject p = pv.toObject();
        auto *box = new QGroupBox(tr("%1: event progress").arg(p["title"].toString()));   // TR: %1 is the event's name (the game's, in English)
        auto *bv = new QVBoxLayout(box);
        auto *t = new QLabel(p["text"].toString());
        t->setWordWrap(true);
        t->setTextInteractionFlags(Qt::TextSelectableByMouse);
        bv->addWidget(t);
        if (p.contains("choices") && !p["state"].isNull()) {   // an event the tool can set (pop'n 10's wishes)
            auto *combo = new QComboBox;
            for (const QJsonValue &cv : p["choices"].toArray())
                combo->addItem(cv.toObject()["name"].toString(), cv.toObject()["value"].toString());
            auto *row = new QHBoxLayout;
            row->addWidget(combo, 1);
            auto *apply = new QPushButton(tr("Apply"));
            apply->setEnabled(!m_running);
            row->addWidget(apply);
            bv->addLayout(row);
            QString id = p["id"].toString();
            connect(apply, &QPushButton::clicked, this, [this, id, combo] {
                applyAll({id + "=" + combo->currentData().toString()});
            });
        }
        v->addWidget(box);
    }
    for (const QJsonValue &rv : st["rivals"].toArray())   // a player's rivals, kept by the server inside HIRAKU
        addRivals(v, rv.toObject());
    for (const QJsonValue &nv : st["notes"].toArray()) {
        QJsonObject n = nv.toObject();
        auto *box = new QGroupBox(n["title"].toString());
        auto *bv = new QVBoxLayout(box);
        auto *t = new QLabel(n["text"].toString().trimmed());
        t->setWordWrap(true);
        t->setTextInteractionFlags(Qt::TextSelectableByMouse);
        bv->addWidget(t);
        v->addWidget(box);
    }
    // pop'n music 12's and 13's ee'MALL songs: locked until bought at the station, or all open (eemall.h)
    if (m_game == "popn12" || m_game == "popn13")
        if (QGroupBox *songs = Eemall::songsBox(m_game, m_content)) v->addWidget(songs);
    addMacros(v);
    v->addStretch(1);
}
