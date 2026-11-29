// SPDX-License-Identifier: GPL-3.0-or-later
// The e-AMUSEMENT pages' program, the launcher's child (webpages.h)
#include "webpages.h"

#include <QCoreApplication>

namespace webpages {

QStringList arguments(const Where &w) {
    QStringList a{"local", "--data", w.data, "--parent"};
    if (!w.web.isEmpty()) a << "--web" << w.web;
    return a;
}

QString addressIn(const QString &line) {
    const int at = line.indexOf("http://");
    if (at < 0) return {};
    int end = at;
    while (end < line.size() && !line[end].isSpace()) end++;
    return line.mid(at, end - at);
}

}  // namespace webpages

WebPages &WebPages::instance() {
    static WebPages *one = [] {   // (the application's child: gone with it, after stop())
        auto *w = new WebPages;
        w->setParent(QCoreApplication::instance());
        return w;
    }();
    return *one;
}

WebPages::WebPages() {
    m_proc.setProcessChannelMode(QProcess::SeparateChannels);
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(15000);
    connect(&m_timeout, &QTimer::timeout, this, [this] { failAll(tr("hiraku-server didn't give the pages' address in time")); });
    connect(&m_proc, &QProcess::readyReadStandardOutput, this, &WebPages::said);
    connect(&m_proc, &QProcess::readyReadStandardError, this, [this] {
        m_err += QString::fromLocal8Bit(m_proc.readAllStandardError());
        if (m_err.size() > 4000) m_err = m_err.right(4000);
    });
    connect(&m_proc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) failAll(tr("hiraku-server could not be started: %1").arg(m_proc.errorString()));
    });
    connect(&m_proc, &QProcess::finished, this, [this] {
        if (m_stopping) return;
        const QString last = m_err.trimmed().section('\n', -1);
        // TR: %1 is what the program said last (in English), or nothing
        failAll(tr("hiraku-server stopped before it gave the pages' address. %1").arg(last));
    });
}

WebPages::~WebPages() { stop(); }

void WebPages::address(const webpages::Where &w, Done done) {
    if (running() && !(w == m_where)) stop();   // (another folder: another program)
    m_waiting.push_back(std::move(done));
    m_timeout.start();
    if (running()) {
        tell("url");
        return;
    }
    m_where = w;
    m_out.clear(), m_err.clear();
    m_proc.start(w.server, webpages::arguments(w));
    if (m_proc.waitForStarted(5000) && m_game) tell("game on");   // (else errorOccurred has said why)
}

void WebPages::said() {
    m_out += m_proc.readAllStandardOutput();
    for (int nl; (nl = m_out.indexOf('\n')) >= 0;) {
        const QString line = QString::fromLocal8Bit(m_out.left(nl)).trimmed();
        m_out.remove(0, nl + 1);
        const QString url = webpages::addressIn(line);
        if (url.isEmpty() || m_waiting.empty()) continue;
        Done d = std::move(m_waiting.front());
        m_waiting.erase(m_waiting.begin());
        if (m_waiting.empty()) m_timeout.stop();
        d(url, {});
    }
    if (m_out.size() > 65536) m_out.clear();   // (no line: nothing kept of it)
}

void WebPages::failAll(const QString &why) {
    m_timeout.stop();
    std::vector<Done> all;
    all.swap(m_waiting);
    for (Done &d : all) d({}, why);
}

void WebPages::tell(const QByteArray &line) {
    if (running()) m_proc.write(line + "\n");
}

void WebPages::setGameRunning(bool on) {
    if (on == m_game) return;
    m_game = on;
    tell(on ? "game on" : "game off");
}

void WebPages::stop() {
    if (!running()) return;
    m_stopping = true;   // (no "stopped" for an end asked for)
    m_proc.closeWriteChannel();
    if (!m_proc.waitForFinished(3000)) {
        m_proc.kill();
        m_proc.waitForFinished(2000);
    }
    m_stopping = false;
    failAll(tr("The e-AMUSEMENT pages were closed before they opened"));
}
