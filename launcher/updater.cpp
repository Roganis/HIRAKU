// SPDX-License-Identifier: GPL-3.0-or-later
#include "updater.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QTextBrowser>
#include <QUrl>
#include <QVBoxLayout>

#include "config.h"
#include "language.h"
#include "pythonstart.h"
#include "shell/sys.h"
#include "shell/version.h"

namespace upd {

QString packageRoot() { return QDir::cleanPath(QCoreApplication::applicationDirPath() + "/.."); }

QString currentVersion() {
    QFile f(packageRoot() + "/VERSION");
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()).trimmed() : QString();
}

QString versionText(const QString &version) { return QString::fromStdString(hk::version::text(version.toStdString())); }

QString channel() { return cfg::settings().value("updates/channel").toString() == "beta" ? "beta" : "stable"; }

bool isBeta(const QJsonObject &rel) {
    return rel["prerelease"].toBool() || hk::version::beta_of(rel["latest"].toString().toStdString()) > 0;
}

QString releaseName(const QJsonObject &rel) {
    return isBeta(rel) ? "HIRAKU " + versionText(rel["latest"].toString()) : rel["name"].toString();
}

bool available() { return !currentVersion().isEmpty() && QFileInfo::exists(packageRoot() + "/tools/update.py"); }

bool applying() { return hk::sys::file_lock_held((packageRoot() + "/update-lock").toLocal8Bit().toStdString()); }

bool cutShort() { return QFileInfo::exists(packageRoot() + "/update-journal"); }

void cleanUp() {
    // an update going on, or one cut short: update-old/ may hold the only copy of the old files,
    // update-new/ the only one of the new, and update/ the script that sorts them out
    if (applying() || cutShort()) return;
    for (const char *d : {"/update", "/update-old", "/update-new"}) {
        QDir dir(packageRoot() + d);
        if (dir.exists()) dir.removeRecursively();   // what is still in use stays, for next time
    }
    QFile::remove(packageRoot() + "/update-lock");
}

namespace {

// (a script from before the journal has no "recover", and would end without starting the launcher again)
bool knowsRecover(const QString &script) {
    QFile f(script);
    return f.open(QIODevice::ReadOnly) && f.readAll().contains("def cmd_recover(");
}

bool startScript(const QString &ownPython, const QStringList &args, const QString &root) {
    if (QFileInfo::exists(ownPython) && QProcess::startDetached(ownPython, args, root)) return true;
    const QStringList sys = cfg::python();   // a package without its own Python
    return !sys.isEmpty() && QProcess::startDetached(sys[0], sys.mid(1) + args, root);
}

}  // namespace

bool startApply(QString *error) {
    // the new package's own Python and update.py do it, so nothing they run from is replaced
    const QString root = packageRoot(), neu = root + "/update/new/hiraku";
#ifdef Q_OS_WIN
    const QString py = neu + "/python/python.exe";
#else
    const QString py = neu + "/python/bin/python3";
#endif
    const QStringList args{neu + "/tools/update.py", "apply", root, neu, "--wait",
                           QString::number(QCoreApplication::applicationPid()), "--restart"};
    if (startScript(py, args, root)) return true;
    if (error) *error = language::tr("Updater", "Python could not be started to put the new files in.");
    return false;
}

bool resume(bool once, QString *error) {
    const QString root = packageRoot(), neu = root + "/update/new/hiraku";
    if (once) {
        // the journal's time changes with every step the script gets through
        const QString now = QString::number(QFileInfo(root + "/update-journal").lastModified().toMSecsSinceEpoch());
        if (cfg::settings().value("updates/resumed").toString() == now) return false;
        cfg::settings().setValue("updates/resumed", now);
        cfg::settings().sync();
    }
    // The download is still there: the update started again finishes the one cut short, or does
    // it over, whichever it needs
    if (QFileInfo::exists(neu + "/VERSION") && knowsRecover(neu + "/tools/update.py")) return startApply(error);
    // Else the newest script the folder has: the new one where it waits to go in, or the folder's own
    QString script = root + "/update-new/tools/update.py";
    if (!knowsRecover(script)) script = root + "/tools/update.py";
    if (!knowsRecover(script)) {
        if (error) *error = language::tr("Updater", "This copy has no script that can put the update right.");
        return false;
    }
    const QStringList args{script, "recover", root, "--wait", QString::number(QCoreApplication::applicationPid()), "--restart"};
    if (startScript(QString(), args, root)) return true;
    if (error) *error = language::tr("Updater", "Python could not be started to put the update right.");
    return false;
}

bool offerResume(QWidget *parent, const QString &why) {
    QMessageBox box(QMessageBox::Warning, "HIRAKU",
                    language::tr("Updater", "An update was cut short and hasn't been put right: this folder may be part the old "
                                            "version, part the new, and some games may not start."),
                    QMessageBox::NoButton, parent);
    // TR: "Try again" is the button of that name
    box.setInformativeText((why.isEmpty() ? QString() : why + "\n\n") +
                           language::tr("Updater", "Try again closes the launcher and has another go. If that keeps failing, unpack the "
                                                   "release's package over this folder: your games, saves and settings stay as they are."));
    QPushButton *again = box.addButton(language::tr("Updater", "Try again"), QMessageBox::AcceptRole);
    box.addButton(language::tr("Updater", "Not now"), QMessageBox::RejectRole);
    box.exec();
    if (box.clickedButton() != again) return false;
    QString err;
    if (resume(false, &err)) return true;
    QMessageBox::warning(parent, "HIRAKU", err);
    return false;
}

}  // namespace upd

namespace {

QString script() { return upd::packageRoot() + "/tools/update.py"; }

// the last lines the script wrote, as its error
QString lastLines(const QByteArray &out) {
    const QStringList l = QString::fromUtf8(out).trimmed().split('\n');
    return l.mid(std::max<qsizetype>(0, l.size() - 3)).join('\n');
}

}  // namespace

UpdateCheck::UpdateCheck(QObject *parent) : QObject(parent) {
    connect(&m_proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
        const QByteArray out = m_proc.readAllStandardOutput();
        const QJsonObject rel = QJsonDocument::fromJson(out.trimmed().split('\n').last()).object();
        if (st == QProcess::NormalExit && code == 0 && !rel.isEmpty()) emit done(true, rel, {});
        else if (const QByteArray all = m_proc.readAllStandardError() + out; pystart::failedToStart(QString::fromLocal8Bit(all)))
            emit done(false, {}, QString::fromLocal8Bit(all).trimmed());   // (Python itself didn't start: all of what it said)
        else emit done(false, {}, lastLines(all));
    });
    connect(&m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) emit done(false, {}, tr("Python could not be started: %1").arg(m_proc.errorString()));   // TR: %1 is the system's reason
    });
}

void UpdateCheck::start() {
    if (m_proc.state() != QProcess::NotRunning) return;
    const QStringList py = cfg::python();
    m_proc.setWorkingDirectory(upd::packageRoot());
    // --save: the answer where the games look (runtime/host/notice.h), so one started on its own
    // doesn't ask GitHub again soon after
    const QString data = cfg::portable() ? upd::packageRoot() + "/user/data"
                                         : QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/hiraku";
    m_proc.start(py[0], py.mid(1) + QStringList{script(), "check", "--save", data + "/update-check.json", "--channel", upd::channel()});
}

UpdateDialog::UpdateDialog(const QJsonObject &rel, QWidget *parent) : QDialog(parent), m_rel(rel) {
    setWindowTitle(tr("Update HIRAKU"));
    auto *v = new QVBoxLayout(this);
    const QString size = QLocale().formattedDataSize(rel["size"].toInteger());
    // TR: %1 is the new version's name ("HIRAKU 0.15.0"), %2 the version in use ("0.14.0"), %3 the download's size
    auto *head = new QLabel(tr("<b>%1</b> is out: this is %2. The download is %3.<br>Your games, saves and "
                               "settings stay as they are; the launcher restarts once it's in.")
                                .arg(upd::releaseName(rel).toHtmlEscaped(), upd::versionText(upd::currentVersion()).toHtmlEscaped(), size));
    head->setWordWrap(true);
    v->addWidget(head);
    auto *notes = new QTextBrowser;
    notes->setOpenExternalLinks(true);
    notes->setMarkdown(rel["notes"].toString());
    v->addWidget(notes, 1);
    m_status = new QLabel;
    m_status->setWordWrap(true);
    m_status->hide();
    v->addWidget(m_status);
    m_bar = new QProgressBar;
    m_bar->hide();
    v->addWidget(m_bar);
    auto *bb = new QDialogButtonBox;
    m_go = bb->addButton(tr("Update and restart"), QDialogButtonBox::AcceptRole);
    bb->addButton(tr("Later"), QDialogButtonBox::RejectRole);
    if (!rel["page"].toString().isEmpty()) {
        auto *page = bb->addButton(tr("Release page"), QDialogButtonBox::HelpRole);
        connect(page, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl(m_rel["page"].toString())); });
    }
    connect(m_go, &QPushButton::clicked, this, &UpdateDialog::download);
    connect(bb, &QDialogButtonBox::rejected, this, &UpdateDialog::reject);
    v->addWidget(bb);
    resize(560, 460);

    connect(&m_proc, &QProcess::readyReadStandardOutput, this, [this] {
        while (m_proc.canReadLine()) {
            const QString line = QString::fromUtf8(m_proc.readLine()).trimmed();
            if (line.startsWith("progress ")) {
                const QStringList p = line.split(' ');
                const qint64 done = p.value(1).toLongLong(), total = p.value(2).toLongLong();
                m_bar->setRange(0, total > 0 ? 1000 : 0);
                if (total > 0) m_bar->setValue((int)(done * 1000 / total));
                m_status->setText(tr("Downloading… %1").arg(QLocale().formattedDataSize(done)));   // TR: %1 is the size downloaded so far
            } else if (line == "unpacking") {
                m_bar->setRange(0, 0);
                m_status->setText(tr("Unpacking…"));
            } else if (line.startsWith("ready ")) {
                m_status->setText(tr("Ready: the launcher closes and starts again."));
            }
        }
    });
    connect(&m_proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus st) {
        if (st == QProcess::NormalExit && code == 0) {
            accept();
            return;
        }
        m_bar->hide();
        const QByteArray err = m_proc.readAllStandardError();
        m_status->setText(tr("The update failed: %1").arg(pystart::failedToStart(QString::fromLocal8Bit(err)) ? pystart::shortText() : lastLines(err)));   // TR: %1 is the update script's last lines (English)
        m_go->setEnabled(true);
        m_go->setText(tr("Try again"));
    });
}

void UpdateDialog::download() {
    // the package's folder must take new files (a copy in a read-only place can't update itself)
    QFileInfo root(upd::packageRoot());
    if (!root.isWritable()) {
        // TR: %1 is HIRAKU's folder
        QMessageBox::warning(this, tr("Update HIRAKU"), tr("%1 can't be written to: download the new "
                                                           "version from the release page instead.").arg(root.filePath()));
        return;
    }
    m_go->setEnabled(false);
    m_status->show();
    m_status->setText(tr("Downloading…"));
    m_bar->setRange(0, 0);
    m_bar->show();
    const QStringList py = cfg::python();
    m_proc.setWorkingDirectory(upd::packageRoot());
    m_proc.start(py[0], py.mid(1) + QStringList{script(), "download", upd::packageRoot() + "/update", "--channel", upd::channel()});
}

void UpdateDialog::reject() {
    if (m_proc.state() != QProcess::NotRunning) {
        m_proc.kill();
        m_proc.waitForFinished(3000);
        QDir(upd::packageRoot() + "/update").removeRecursively();
    }
    QDialog::reject();
}

