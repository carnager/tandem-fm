#include "ui/CommandBar.h"

#include "ui/KeyButton.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCheckBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QSettings>
#include <QVBoxLayout>

namespace tandem {

QString shellQuote(const QString& s)
{
    QString out = s;
    out.replace(QLatin1Char('\''), QLatin1String("'\\''"));
    return QLatin1Char('\'') + out + QLatin1Char('\'');
}

QString expandCommand(const QString& command, const CommandContext& ctx)
{
    QString out;
    for (int i = 0; i < command.size(); ++i) {
        const QChar c = command[i];
        if (c != QLatin1Char('%') || i + 1 >= command.size()) {
            out += c;
            continue;
        }
        const QChar k = command[++i];
        if (k == QLatin1Char('s')) {
            QStringList quoted;
            for (const QString& p : ctx.selection)
                quoted << shellQuote(p);
            out += quoted.join(QLatin1Char(' '));
        } else if (k == QLatin1Char('f')) {
            out += shellQuote(ctx.current);
        } else if (k == QLatin1Char('n')) {
            out += shellQuote(ctx.current.section(QLatin1Char('/'), -1));
        } else if (k == QLatin1Char('d')) {
            out += shellQuote(ctx.dir);
        } else if (k == QLatin1Char('D')) {
            out += shellQuote(ctx.otherDir);
        } else if (k == QLatin1Char('%')) {
            out += QLatin1Char('%');
        } else {
            out += c;
            out += k;
        }
    }
    return out;
}

CommandBar::CommandBar(QWidget* window) : QFrame(window)
{
    makeFloating(this, QStringLiteral("commandBar"), QStringLiteral(
        "#commandTop { background: @header; }"
        "QLabel#commandPrompt { background: @accent; color: @accentText; padding: 6px 10px; font-weight: 700; }"
        "QLineEdit { background: @base; color: @text; border: 2px solid @control; border-radius: 0; padding: 6px 10px; }"
        "QLineEdit:focus { border-color: @accent; }"
        "#commandHint { background: @window; border-top: 1px solid @border; }"
        "QCheckBox { color: @text; }"),
                 true, true);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    auto* top = new QWidget(this);
    top->setObjectName(QStringLiteral("commandTop"));
    top->setAttribute(Qt::WA_StyledBackground);
    auto* row = new QHBoxLayout(top);
    row->setContentsMargins(10, 9, 12, 9);
    row->setSpacing(8);
    auto* prompt = new QLabel(QStringLiteral("$"), top);
    prompt->setObjectName(QStringLiteral("commandPrompt"));
    QFont pf = monoFont();
    pf.setWeight(QFont::Bold);
    prompt->setFont(pf);
    prompt->setAlignment(Qt::AlignCenter);
    m_edit = new QLineEdit(top);
    m_edit->setFont(monoFont());
    connect(&ThemeNotifier::instance(), &ThemeNotifier::changed, m_edit, [this, prompt] {
        m_edit->setFont(monoFont());
        QFont f = monoFont();
        f.setWeight(QFont::Bold);
        prompt->setFont(f);
    });
    m_edit->installEventFilter(this);
    m_terminal = new QCheckBox(tr("in terminal"), top);
    m_terminal->setFocusPolicy(Qt::NoFocus);
    m_terminal->setToolTip(tr("Run in a terminal window, for interactive commands (Ctrl+Enter)"));
    row->addWidget(prompt);
    row->addWidget(m_edit, 1);
    row->addWidget(m_terminal);
    layout->addWidget(top);
    m_hint = new KeyHintBar(this);
    m_hint->setObjectName(QStringLiteral("commandHint"));
    layout->addWidget(m_hint);
    hide();
    if (window)
        window->installEventFilter(this);
}

void CommandBar::open(const QString& hint)
{
    if (!isVisible())
        m_returnFocus = QApplication::focusWidget();
    m_history = QSettings().value(QStringLiteral("commands/history")).toStringList();
    m_historyPos = -1;
    m_hint->setText(hint + QStringLiteral("\n") +
                    tr("%s marked files · %f file · %n name · %d this folder · %D other panel\n"
                       "Enter: run in background   ·   Ctrl+Enter: in terminal   ·   ↑↓: history"));
    m_edit->clear();
    place();
    show();
    raise();
    m_edit->setFocus();
}

void CommandBar::close()
{
    if (m_returnFocus)
        m_returnFocus->setFocus();
    hide();
}

void CommandBar::place()
{
    QWidget* w = parentWidget();
    const int width = qMin(900, w->width() - 40);
    setFixedWidth(width);
    adjustSize();
    const int bottomGap = qRound(64 * interfaceScale());
    move((w->width() - width) / 2, qMax(10, w->height() - height() - bottomGap));
}

bool CommandBar::eventFilter(QObject* obj, QEvent* e)
{
    if (obj == parentWidget()) {
        if (e->type() == QEvent::Resize && isVisible())
            place();
        return false;
    }
    if (obj != m_edit)
        return false;
    if (e->type() == QEvent::ShortcutOverride) {
        e->accept();  // every key belongs to the bar while it's open
        return true;
    }
    if (e->type() == QEvent::FocusOut) {
        hide();
        return false;
    }
    if (e->type() != QEvent::KeyPress)
        return false;
    auto* ke = static_cast<QKeyEvent*>(e);
    switch (ke->key()) {
    case Qt::Key_Escape:
        close();
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter: {
        const QString cmd = m_edit->text().trimmed();
        if (cmd.isEmpty())
            return true;
        m_history.removeAll(cmd);
        m_history.prepend(cmd);
        while (m_history.size() > 50)
            m_history.removeLast();
        QSettings().setValue(QStringLiteral("commands/history"), m_history);
        const bool terminal = m_terminal->isChecked() || (ke->modifiers() & Qt::ControlModifier);
        close();
        emit runRequested(cmd, terminal);
        return true;
    }
    case Qt::Key_Up:
    case Qt::Key_Down: {
        if (m_history.isEmpty())
            return true;
        if (m_historyPos < 0)
            m_draft = m_edit->text();
        m_historyPos += ke->key() == Qt::Key_Up ? 1 : -1;
        m_historyPos = qBound(-1, m_historyPos, int(m_history.size()) - 1);
        m_edit->setText(m_historyPos < 0 ? m_draft : m_history[m_historyPos]);
        return true;
    }
    default:
        return false;
    }
}

}  // namespace tandem
