// SPDX-License-Identifier: GPL-3.0-or-later
#include "eemall.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <utility>

#include "config.h"
#include "language.h"
#include "shell/userdir.h"

// ---- the status ----

EemallWatch::EemallWatch(QObject *parent) : QObject(parent) {
    m_proc.setProcessChannelMode(QProcess::SeparateChannels);
    connect(&m_proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
        eemall::Status s;
        if (st == QProcess::NormalExit && code == 0) s = eemall::parse(m_proc.readAllStandardOutput());
        m_proc.readAllStandardError();
        m_status = s;   // (failed: ok false, nothing shown)
        emit changed();
        if (std::exchange(m_again, false)) refresh();
    });
    connect(&m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        m_status = {};
        emit changed();
    });
}

EemallWatch::~EemallWatch() {
    m_proc.disconnect(this);
    if (m_proc.state() != QProcess::NotRunning) m_proc.kill(), m_proc.waitForFinished(1000);
}

void EemallWatch::refresh() {
    if (m_proc.state() != QProcess::NotRunning) {
        m_again = true;
        return;
    }
    const QString exe = program();
    if (exe.isEmpty()) {
        if (m_status.ok) m_status = {}, emit changed();
        return;
    }
    m_proc.start(exe, eemall::statusArguments(cfg::eamuseDir(), cfg::rootDir(), eemall::cardNumber(card0())));
}

eemall::Status EemallWatch::readNow(int ms) {
    const QString exe = program();
    if (exe.isEmpty()) return {};
    QProcess p;
    p.start(exe, eemall::statusArguments(cfg::eamuseDir(), cfg::rootDir(), eemall::cardNumber(card0())));
    if (!p.waitForFinished(ms) || p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        p.kill();
        return {};
    }
    return eemall::parse(p.readAllStandardOutput());
}

QString EemallWatch::program() {
    for (const QString &d : {cfg::binDir(), QCoreApplication::applicationDirPath()}) {
        const QString f = QDir(d).filePath(cfg::exeName("hiraku-eamuse"));
        if (QFileInfo(f).isFile()) return f;
    }
    return {};
}

QString EemallWatch::card0() { return cfg::settings().value("eamuse/card0").toString().trimmed().toUpper(); }

eemall::Card EemallWatch::card0State() {
    // the saves' folder as the station finds pop'n 9's cards (runtime/pc/core.cpp: hk::user_data_dir)
    return eemall::card(card0(), hk::user_data_dir(QDir::toNativeSeparators(cfg::rootDir()).toLocal8Bit().toStdString()));
}

bool EemallWatch::stationInstalled() { return QFileInfo::exists(cfg::rootDir() + "/dumps/eemall/machine.txt"); }

QList<eemall::Setting> EemallWatch::settings(QString *err) {
    const QString exe = program();
    if (exe.isEmpty()) {
        *err = QDir::toNativeSeparators(QDir(cfg::binDir()).filePath(cfg::exeName("hiraku-eamuse")));
        return {};
    }
    QProcess p;
    p.start(exe, {"--data", cfg::eamuseDir(), "--settings", "eemall"});
    if (!p.waitForFinished(5000) || p.exitCode() != 0) {
        *err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        p.kill();
        return {};
    }
    return eemall::parseSettings(p.readAllStandardOutput());
}

bool EemallWatch::set(const QString &name, const QString &value, QString *err) {
    const QString exe = program();
    if (exe.isEmpty()) {
        *err = QDir::toNativeSeparators(QDir(cfg::binDir()).filePath(cfg::exeName("hiraku-eamuse")));
        return false;
    }
    QDir().mkpath(cfg::eamuseDir());
    QProcess p;
    p.start(exe, {"--data", cfg::eamuseDir(), "--set", "eemall", name, value});
    if (!p.waitForFinished(5000) || p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
        *err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        p.kill();
        return false;
    }
    return true;
}

// ---- what is said ----

QString Eemall::shown(const QString &card) { return QString::fromUtf8("\xE2\x80\xA6") + card.right(4); }

QString Eemall::cardLine(eemall::Card c, const QString &card) {
    switch (c) {
    // TR: %1 is the card's last four digits ("…4E5F"); card 0 is Settings > e-AMUSEMENT's first card
    case eemall::Card::Ready: return tr("<b>Card:</b> card 0 (%1) is ready: pop'n music 9 has played it.").arg(shown(card));
    case eemall::Card::NeverPlayed:
        // TR: %1 is the card's last four digits ("…4E5F")
        return tr("<b>Card:</b> play a credit of pop'n music 9 with card 0 (%1) first: the station turns away a card pop'n "
                  "music 9 has never played.").arg(shown(card));
    case eemall::Card::NotANumber:
        return tr("<b>Card:</b> card 0 in Settings &gt; e-AMUSEMENT isn't a card number (16 letters and digits, E004…): the "
                  "station turns it away. <a href=\"eemall-card0\">Settings…</a>");
    case eemall::Card::NoNumber: break;
    }
    return tr("<b>Card:</b> no card number set. Give card 0 in Settings &gt; e-AMUSEMENT the number of your pop'n music 9 card: "
              "the station takes that card. <a href=\"eemall-card0\">Settings…</a>");
}

QString Eemall::shopLine(const eemall::Status &s, bool making) {
    if (making) return tr("<b>Shop:</b> being made…");
    if (s.shopMade) {
        const bool both = s.shopGames.contains("popn12") && s.shopGames.contains("popn13");
        // TR: where the shop's songs come from, after "N songs"
        const QString from = both ? tr("from pop'n music 12 and 13") : s.shopGames.contains("popn13") ? tr("from pop'n music 13")
                                                                                                    : tr("from pop'n music 12");
        QString l = "<b>" + tr("Shop:") + "</b> " + language::trn("Eemall", "%n song", "%n songs", std::max(0, s.shopSongs)) + " " + from;
        // TR: a song's price in RECORDS, after the songs' count
        if (s.price > 0) l += ", " + language::trn("Eemall", "%n point each", "%n points each", s.price);
        l += ".";
        // TR: after the shop's price, when the station's setting "A song's price" is another (%1 points)
        if (!eemall::shopPriceCall(s).isEmpty()) l += " " + tr("The price setting is %1 points: the shop isn't made again at it yet.").arg(s.setting("song_price", 0));
        return l;
    }
    if (s.whyNone == "no_popn12_13" || s.whyNone == "no_station")
        return tr("<b>Shop:</b> none. It sells the ee'MALL songs of pop'n music 12 and 13, and neither is added: add pop'n music 12 "
                  "or 13 to open RECORDS and POLICE BOX.");
    if (s.whyNone == "no_songs_read")
        return tr("<b>Shop:</b> none. The ee'MALL songs of your pop'n music 12 or 13 couldn't be read: make it again, and the log "
                  "says why.");
    if (s.whyNone == "failed")
        // TR: %1 is what the shop's tool said, in English
        return tr("<b>Shop:</b> making it failed: %1").arg(s.detail.isEmpty() ? QString("?") : s.detail.toHtmlEscaped());
    return tr("<b>Shop:</b> not made yet.");
}

QString Eemall::closedLine(bool shop) {
    return shop ? tr("<b>Closed by design:</b> GOODS, the DJ mini-game and the POST OFFICE's mail (Konami's goods, songs and "
                     "mail are lost). Not a fault.")
                : tr("<b>Closed by design:</b> GOODS, the DJ mini-game and the POST OFFICE's mail (Konami's goods, songs and "
                     "mail are lost), and RECORDS and POLICE BOX until there is a shop. Not a fault.");
}

QString Eemall::creditsLine(const eemall::Status &s) {
    if (s.stationModeWhy == "off_by_setting") return tr("No ee'MALL points from pop'n credits: the station's setting \"Station mode\" is off.");
    if (!s.stationMode) return tr("pop'n credits earn ee'MALL points once the station has started once.");
    // TR: %1 is a number of points
    return tr("A pop'n credit played with a card earns %1 ee'MALL points.").arg(s.setting("credit_points", 100));
}

QString Eemall::stationHtml(const eemall::Status &s, eemall::Card c, const QString &card, bool making, bool canMake) {
    QString h = "<p>" + cardLine(c, card) + "</p>";
    if (s.hasCard) {
        h += "<p>" + (s.konamiId ? tr("<b>KONAMI ID:</b> registered.")
                                 : tr("<b>KONAMI ID:</b> none yet. Register one at the station: it asks at the first visit. The "
                                      "pop'n games open ee'MALL songs only for a card with one.")) + "</p>";
        QString p;
        if (!s.visited && !s.points && !s.pointsWaiting)
            p = tr("<b>Points:</b> none yet: the mini-games and pop'n credits played with the card earn them.");
        else {
            // TR: the card's points at the station
            p = "<b>" + tr("Points:") + "</b> " + QString::number(s.points);
            // TR: after the points: those not handed to the station yet
            if (s.pointsWaiting > 0) p += ", " + tr("and %1 waiting from pop'n credits (handed over at the next visit)").arg(s.pointsWaiting);
            p += ". " + language::trn("Eemall", "%n ticket.", "%n tickets.", s.tickets);
            // TR: %1 is a date (2027-01-27): the points and tickets go 60 days after the last visit
            if (!s.keptUntil.isEmpty()) p += " " + tr("Kept until %1.").arg(s.keptUntil.toHtmlEscaped());
            // TR: songs the card bought at RECORDS
            if (s.owned > 0) p += " " + language::trn("Eemall", "%n song bought.", "%n songs bought.", s.owned);
        }
        h += "<p>" + p + " " + creditsLine(s) + "</p>";
    } else {
        h += "<p>" + creditsLine(s) + "</p>";
    }
    QString shop = shopLine(s, making);
    // TR: a link: tools/eemall_catalogue.py run again
    if (canMake && !making) shop += " <a href=\"eemall-shop\">" + (s.shopMade ? tr("Make it again") : tr("Make it now")) + "</a>";
    h += "<p>" + shop + "</p>";
    h += "<p>" + closedLine(s.shopMade) + "</p>";
    QStringList links;
    // TR: a link: the e-AMUSEMENT pages at card 0's page, whose ee'MALL part shows its points and songs
    if (!eemall::cardNumber(card).isEmpty()) links << "<a href=\"eemall-card\">" + tr("The card's page") + "</a>";
    links << "<a href=\"eemall-settings\">" + tr("Station settings…") + "</a>";
    h += "<p>" + links.join(" · ") + "</p>";
    return h;
}

QString Eemall::gameHtml(const QString &game, const eemall::Status &s, eemall::Card c, const QString &card) {
    QString l;
    const QString credits = creditsLine(s);
    QString waiting;
    if (s.hasCard && s.pointsWaiting > 0)
        // TR: %1 is a number of points; card 0 is Settings > e-AMUSEMENT's first card
        waiting = " " + tr("Card 0 has %1 points waiting for its next visit.").arg(s.pointsWaiting);
    if (game == "popn9") {
        l = tr("its card is the station's card: a card never played on pop'n music 9 is turned away there.") + " " + credits + waiting;
        // TR: %1 is the card's last four digits ("…4E5F")
        if (c == eemall::Card::Ready) l += " " + tr("Card 0 (%1) is ready for the station.").arg(shown(card));
        else if (c == eemall::Card::NeverPlayed) l += " " + tr("Play a credit with card 0 (%1) before visiting the station.").arg(shown(card));
    } else if (game == "popn10" || game == "popn11") {
        l = credits + waiting + " " + tr("This game's own ee'MALL songs came over the network and are lost: none to buy.");
    } else if (game == "popn12" || game == "popn13") {
        const int have = game == "popn12" ? s.songs12 : s.songs13;
        if (s.songsOpen)
            l = tr("all 87 of its ee'MALL songs are open (the setting \"ee'MALL songs open without buying\"), for a card with a "
                   "KONAMI ID.");
        else if (s.stationMode)
            l = (s.hasCard ? tr("%1 of its 87 ee'MALL songs bought with card 0 at the station's RECORDS; the others stay locked "
                                "until bought.").arg(have)
                           : tr("its 87 ee'MALL songs are sold at the station's RECORDS and stay locked until bought.")) +
                " " + tr("A song shows only for a card with a KONAMI ID.");
        else
            l = tr("its 87 ee'MALL songs are sold at the station's RECORDS once it has started once.");
        l += " " + credits + waiting + " " + tr("Game &gt; Unlocks… can open them all.");
    } else if (game == "popn14") {
        l = credits + waiting + " " + tr("Its own ee'MALL songs open by its Unlocks level (Game &gt; Unlocks…), not at the station.");
    } else {
        return {};
    }
    return "<p><b>ee'MALL:</b> " + l + "</p>";
}

bool Eemall::startNoticeWanted(const eemall::Status &s, eemall::Card c) { return (s.ok && !s.shopMade) || c != eemall::Card::Ready; }

QMessageBox *Eemall::startBox(QWidget *parent, const eemall::Status &s, eemall::Card c, const QString &card) {
    QStringList lines;
    if (c == eemall::Card::NoNumber || c == eemall::Card::NotANumber)
        lines << tr("Card 0 has no card number (Settings > e-AMUSEMENT): the station is given a card never played, and turns it "
                    "away. Give card 0 the number of your pop'n music 9 card.");
    else if (c == eemall::Card::NeverPlayed)
        // TR: %1 is the card's last four digits ("…4E5F")
        lines << tr("pop'n music 9 has never played card 0 (%1): the station turns it away. Play a credit of pop'n music 9 with "
                    "it first.").arg(shown(card));
    if (s.ok && !s.shopMade)
        lines << (s.whyNone == "no_popn12_13" ? tr("There is no shop: it sells the ee'MALL songs of pop'n music 12 and 13, and neither is "
                                                   "added. RECORDS and POLICE BOX stay closed, and test mode's SHOP SERVER CHECK says "
                                                   "FAILED.")
                                              : tr("There is no shop yet (the station's panel says why). RECORDS and POLICE BOX stay "
                                                   "closed, and test mode's SHOP SERVER CHECK says FAILED."));
    lines << tr("GOODS, the DJ mini-game and the POST OFFICE's mail are closed in every case: Konami's goods, songs and mail are lost.");
    auto *box = new QMessageBox(QMessageBox::Information, tr("ee'MALL 1st Avenue"), tr("Before the station starts"), QMessageBox::NoButton, parent);
    box->setInformativeText(lines.join("\n\n"));
    box->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->addButton(tr("Start anyway"), QMessageBox::AcceptRole);
    box->addButton(QMessageBox::Cancel);
    box->setCheckBox(new QCheckBox(tr("Don't show this again")));
    return box;
}

QMessageBox *Eemall::addedBox(QWidget *parent, const eemall::Status &s, eemall::Card c, const QString &card) {
    QStringList lines;
    auto plain = [](QString t) {   // (the panel's lines, as plain text)
        t.replace(QRegularExpression("<a [^>]*>[^<]*</a>"), "");
        t.remove(QRegularExpression("<[^>]*>"));
        return t.replace("&gt;", ">").replace("&amp;", "&").trimmed();
    };
    lines << plain(shopLine(s, false)) << plain(cardLine(c, card));
    if (s.hasCard && !s.konamiId) lines << plain(tr("<b>KONAMI ID:</b> none yet. Register one at the station: it asks at the first visit. The "
                                                    "pop'n games open ee'MALL songs only for a card with one."));
    lines << plain(closedLine(s.shopMade));
    auto *box = new QMessageBox(QMessageBox::Information, tr("ee'MALL 1st Avenue"), tr("The ee'MALL station now"), QMessageBox::Ok, parent);
    box->setInformativeText(lines.join("\n\n") + "\n\n" + tr("The station's panel in the list says the same, with its settings."));
    box->setTextInteractionFlags(Qt::TextSelectableByMouse);
    return box;
}

QGroupBox *Eemall::songsBox(const QString &game, QWidget *parent) {
    (void)game;   // (one setting for pop'n 12 and 13; a song bought opens in both that have it)
    const eemall::Status s = EemallWatch::readNow();
    if (!s.ok) return nullptr;
    const bool station = EemallWatch::stationInstalled();
    // TR: a group on pop'n music 12's and 13's Unlocks page
    auto *box = new QGroupBox(tr("ee'MALL songs"), parent);
    auto *v = new QVBoxLayout(box);
    auto *now = new QLabel;
    now->setWordWrap(true);
    v->addWidget(now);
    auto *combo = new QComboBox;
    // TR: the two values of the station's setting songs_open
    combo->addItem(tr("Locked until bought at the station"), 0);
    combo->addItem(tr("All open"), 1);
    combo->setCurrentIndex(s.songsOpen ? 1 : 0);
    v->addWidget(combo);
    auto *what = new QLabel;
    what->setWordWrap(true);
    v->addWidget(what);
    const auto say = [now, what, combo, s, station](bool open) {
        // TR: %1 is how many of the 87 songs card 0 bought at the station
        const QString bought = s.hasCard ? " " + tr("Card 0 bought %1 of them.").arg(s.boughtD11) : QString();
        if (open) now->setText(tr("Now: <b>all 87 open</b>, bought or not."));
        else if (station) now->setText(tr("Now: <b>locked until bought</b> at the station's RECORDS.") + bought);
        else now->setText(tr("Now: <b>closed</b>. These songs come with the ee'MALL station (ee'MALL 1st Avenue): add it to buy them "
                             "with points, or open them all here."));
        what->setText(combo->currentData().toInt() ? tr("All 87 of pop'n music 12's and 13's ee'MALL songs, bought or not.")
                                                    : station ? tr("Only the songs bought at the station, as in the arcade.")
                                                              : tr("None until the station is added and they are bought there."));
    };
    auto isOpen = std::make_shared<bool>(s.songsOpen);   // (the setting as written last)
    say(*isOpen);
    QObject::connect(combo, &QComboBox::currentIndexChanged, box, [say, isOpen] { say(*isOpen); });
    auto *how = new QLabel("<i>" + tr("A song shows only for a card with a KONAMI ID (registered at the station, which asks at the first "
                                      "visit). Apply writes it to the server inside HIRAKU, for pop'n music 12 and 13 both: it counts "
                                      "from the next card read.") + "</i>");
    how->setWordWrap(true);
    v->addWidget(how);
    auto *apply = new QPushButton(tr("Apply"));
    v->addWidget(apply, 0, Qt::AlignRight);
    QObject::connect(apply, &QPushButton::clicked, box, [box, combo, say, isOpen] {
        QString err;
        const bool open = combo->currentData().toInt() == 1;
        if (!EemallWatch::set("songs_open", open ? "1" : "0", &err))
            QMessageBox::warning(box, tr("ee'MALL songs"), tr("The setting couldn't be written: %1").arg(err));
        else say(*isOpen = open);
    });
    return box;
}

// ---- the station's settings ----

namespace {
struct Known {
    const char *name;
    const char *label, *help;
    QList<QPair<int, const char *>> choices;   // none: a number box
    const char *unit = nullptr;                // after the number
};
// (names in English, shown translated: StationSettingsDialog::tr)
const QList<Known> &known() {
    static const QList<Known> k = {
        {"song_price", QT_TRANSLATE_NOOP("StationSettingsDialog", "A song's price"),
         QT_TRANSLATE_NOOP("StationSettingsDialog", "In points, at the station's RECORDS. HIRAKU's guess: Konami's prices are lost. A "
                                                    "change makes the shop again."),
         {}, QT_TRANSLATE_NOOP("StationSettingsDialog", " points")},
        {"credit_points", QT_TRANSLATE_NOOP("StationSettingsDialog", "Points a pop'n credit earns"),
         QT_TRANSLATE_NOOP("StationSettingsDialog", "For a credit of pop'n music 9 to 14 played with a card, handed to the station at "
                                                    "the card's next visit. HIRAKU's guess."),
         {}, QT_TRANSLATE_NOOP("StationSettingsDialog", " points")},
        {"restaurant_gift", QT_TRANSLATE_NOOP("StationSettingsDialog", "The RESTAURANT's free dish"),
         QT_TRANSLATE_NOOP("StationSettingsDialog", "A dish worth 500 points, given for nothing."),
         {{0, QT_TRANSLATE_NOOP("StationSettingsDialog", "Never")},
          {1, QT_TRANSLATE_NOOP("StationSettingsDialog", "Once a day per card")},
          {2, QT_TRANSLATE_NOOP("StationSettingsDialog", "On every visit")}}},
        {"restaurant_specials", QT_TRANSLATE_NOOP("StationSettingsDialog", "The RESTAURANT's specials"),
         QT_TRANSLATE_NOOP("StationSettingsDialog", "The menu's two specials on a visit without the free dish; one left out shows as "
                                                    "sold out."),
         {{0, QT_TRANSLATE_NOOP("StationSettingsDialog", "Neither")},
          {1, QT_TRANSLATE_NOOP("StationSettingsDialog", "The 1,000,000-point dish (the dish-washing job)")},
          {2, QT_TRANSLATE_NOOP("StationSettingsDialog", "The 5-point dish (the eating contest)")},
          {3, QT_TRANSLATE_NOOP("StationSettingsDialog", "Both")}}},
        {"songs_open", QT_TRANSLATE_NOOP("StationSettingsDialog", "ee'MALL songs open without buying"),
         QT_TRANSLATE_NOOP("StationSettingsDialog", "pop'n music 12 and 13 get all 87 of their ee'MALL songs, bought or not; a song "
                                                    "still shows only for a card with a KONAMI ID."),
         {{0, QT_TRANSLATE_NOOP("StationSettingsDialog", "Locked until bought at the station")},
          {1, QT_TRANSLATE_NOOP("StationSettingsDialog", "All open")}}},
        {"station", QT_TRANSLATE_NOOP("StationSettingsDialog", "Station mode"),
         QT_TRANSLATE_NOOP("StationSettingsDialog", "On: pop'n music 12 and 13 keep their ee'MALL songs locked until bought, and pop'n "
                                                    "credits earn points. Off: the pop'n games as before the station."),
         {{-1, QT_TRANSLATE_NOOP("StationSettingsDialog", "On once the station has started (automatic)")},
          {0, QT_TRANSLATE_NOOP("StationSettingsDialog", "Off")},
          {1, QT_TRANSLATE_NOOP("StationSettingsDialog", "On")}}},
    };
    return k;
}
}  // namespace

StationSettingsDialog::StationSettingsDialog(QWidget *parent) : QDialog(parent) {
    setWindowTitle(tr("ee'MALL station settings"));
    auto *v = new QVBoxLayout(this);
    QString err;
    QList<eemall::Setting> rows = EemallWatch::settings(&err);
    auto *intro = new QLabel(rows.isEmpty() ? tr("The settings couldn't be read: %1").arg(err.toHtmlEscaped())
                                            : tr("Kept by the server inside HIRAKU, for the station and the pop'n games. They count "
                                                 "from the next card read."));
    intro->setWordWrap(true);
    v->addWidget(intro);
    // the ones this dialog knows in its order, then any other the server has
    std::stable_sort(rows.begin(), rows.end(), [](const eemall::Setting &a, const eemall::Setting &b) {
        auto at = [](const QString &n) {
            for (int i = 0; i < known().size(); i++)
                if (n == known()[i].name) return i;
            return 1000;
        };
        return at(a.name) < at(b.name);
    });
    auto *grid = new QGridLayout;
    grid->setColumnStretch(1, 1);
    grid->setHorizontalSpacing(12);
    int r = 0;
    for (const eemall::Setting &s : rows) {
        if (!s.number) continue;   // (none of the station's is text)
        const Known *k = nullptr;
        for (const Known &kn : known())
            if (s.name == kn.name) k = &kn;
        QWidget *edit;
        const int value = s.value().toInt();
        if (k && !k->choices.isEmpty()) {
            auto *c = new QComboBox;
            for (const auto &[n, label] : k->choices)
                if (n >= s.min && n <= s.max) c->addItem(tr(label), n);
            c->setCurrentIndex(std::max(0, c->findData(value)));
            edit = c;
        } else {
            auto *b = new QSpinBox;
            b->setRange((int)s.min, (int)std::min<long>(s.max, 99999999));
            b->setValue(value);
            if (k && k->unit) b->setSuffix(tr(k->unit));
            b->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            edit = b;
        }
        auto *name = new QLabel("<b>" + (k ? tr(k->label) : s.label).toHtmlEscaped() + "</b>");
        name->setBuddy(edit);
        auto *help = new QLabel(k ? tr(k->help) : s.help);
        help->setWordWrap(true);
        QFont small = help->font();
        small.setPointSizeF(small.pointSizeF() * 0.92);
        help->setFont(small);
        help->setContentsMargins(0, 0, 0, 8);
        grid->addWidget(name, r, 0, Qt::AlignLeft | Qt::AlignVCenter);
        grid->addWidget(edit, r, 1, Qt::AlignLeft | Qt::AlignVCenter);
        grid->addWidget(help, r + 1, 0, 1, 2);
        r += 2;
        m_rows << Row{s, edit};
    }
    v->addLayout(grid);
    v->addStretch(1);
    auto *bb = new QDialogButtonBox(rows.isEmpty() ? QDialogButtonBox::Close : QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    connect(bb, &QDialogButtonBox::accepted, this, &StationSettingsDialog::accept);
    connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
    v->addWidget(bb);
    resize(std::max(560, sizeHint().width()), sizeHint().height());
}

void StationSettingsDialog::accept() {
    QStringList failed;
    for (const Row &row : m_rows) {
        int value;
        if (auto *c = qobject_cast<QComboBox *>(row.edit)) value = c->currentData().toInt();
        else value = static_cast<QSpinBox *>(row.edit)->value();
        if (QString::number(value) == row.s.value()) continue;
        // (the default chosen again: the setting goes, as --set "" does)
        const QString to = QString::number(value) == row.s.byDefault ? QString() : QString::number(value);
        QString err;
        if (!EemallWatch::set(row.s.name, to, &err)) failed << row.s.name + ": " + err;
        else if (row.s.name == "song_price") m_priceChanged = true;
    }
    if (!failed.isEmpty()) {
        QMessageBox::warning(this, windowTitle(), tr("Not written:\n%1").arg(failed.join("\n")));
        return;
    }
    QDialog::accept();
}
