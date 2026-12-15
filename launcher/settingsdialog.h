// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDialog>
#include <QMap>

#include "theme.h"

class QButtonGroup;
class QLabel;
class QListWidget;
class QStyledItemDelegate;
class QVBoxLayout;

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLineEdit;
class QSpinBox;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(QWidget *parent = nullptr);
    void accept() override;
    theme::Look look() const;   // the look chosen on the Look page (the caller applies it)
    // the language chosen on the General page differs from the one at the dialog's opening (saved as
    // ui/language; it takes effect at the next start: the caller offers to restart)
    bool languageChanged() const { return m_languageChanged; }
protected:
    void resizeEvent(QResizeEvent *e) override;
private:
    QListWidget *m_sections;     // the sections down the side
    QLabel *m_navTitle;
    QStyledItemDelegate *m_painter;
    // its pages, each made into the layout it gets
    void displayPage(QVBoxLayout *v);
    void audioPage(QVBoxLayout *v);
    void eamusePage(QVBoxLayout *v);
    void cabinetPage(QVBoxLayout *v);
    void generalPage(QVBoxLayout *v);
    void lookPage(QVBoxLayout *v);
    QButtonGroup *m_look;
    QSpinBox *m_scale, *m_audioMs, *m_volume;
    QCheckBox *m_menuOn, *m_menuAtStart, *m_menuPictures;
    QCheckBox *m_powerPlan = nullptr;      // Windows' power plan while a game runs (Windows only)   // the game menu (General)
    QDoubleSpinBox *m_menuHold;
    QLineEdit *m_menuKey;
    QComboBox *m_menuGames;
    QCheckBox *m_fullscreen, *m_splitScreens, *m_displaySync, *m_fineSound, *m_evenVolume, *m_audioFixed, *m_priority, *m_audioExclusive = nullptr, *m_socket, *m_lightsOverlay, *m_fastBoot, *m_hideLauncher, *m_checkUpdates, *m_betaUpdates;
    QComboBox *m_picture, *m_audioDevice, *m_audioBuffer;
    QMap<QString, QString> m_shaderKeys;    // the in-game shader settings' controls, by action
    QComboBox *m_pyRenderer;                // the Konami Python games' GS: Vulkan, OpenGL, software
    QComboBox *m_motion;                    // on a fast display: frames held, smooth motion, the CRT beam
    QComboBox *m_statsOverlay;              // the performance overlay from the start (runtime/host/statsview.h)
    QComboBox *m_recFormat, *m_recEncoder, *m_recScale;   // F6's recordings (recording.h, runtime/host/record.h)
    QDoubleSpinBox *m_beamGamma, *m_beamGain;
    QLineEdit *m_soundfont, *m_root, *m_bin, *m_nvram, *m_extra;
    QCheckBox *m_musicShuffle;               // the launcher's music (music.h)
    QLineEdit *m_musicFolder, *m_musicFont;
    QComboBox *m_musicSynth;
    QComboBox *m_place;                     // games' files when added: ask, move into the HIRAKU folder, leave
    // e-AMUSEMENT, as spicecfg's Network page (runtime/shell/eaoptions.h)
    QCheckBox *m_smartea, *m_autopin;
    QComboBox *m_autocard;
    QCheckBox *m_pressTime;                 // pop'n music 15-18: presses judged when they happened
    QSpinBox *m_judgeOffset;                // ... and moved this many milliseconds
    QLineEdit *m_eaUrl, *m_pcbid, *m_eaKey, *m_card[2];
    QComboBox *m_reader[2];                 // serial card readers (runtime/host/readers.h)
    QCheckBox *m_scard, *m_cardio;
    QComboBox *m_bio2;                      // beatmania IIDX's BIO2 board (runtime/host/bio2.h)
    QComboBox *m_popnio;                    // pop'n music's USB I/O board (runtime/host/popnio.h)
    QLineEdit *m_popnioDll;                 // its ezusb.dll
    QComboBox *m_language;                  // the interface's language: "" follows the system, else a code
    bool m_languageChanged = false;
};
