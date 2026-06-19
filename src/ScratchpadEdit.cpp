#include "ScratchpadEdit.h"

#include <QAbstractTextDocumentLayout>
#include <QFocusEvent>
#include <QFont>
#include <QInputMethodEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QRegularExpression>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextCharFormat>
#include <QTextDocument>
#include <QTextLayout>
#include <QTextLine>
#include <QTimer>

#include <algorithm>

namespace {
// Propriété de format custom marquant un run « inlay » (résultat fantôme).
// Un run taggé ainsi : est coloré en accent, est sauté par le curseur, et sera exclu du texte sauvegardé.
const int InlayProperty = QTextFormat::UserProperty + 1;

// Réplique QInputControl::isAcceptableInput (header public indisponible ici) : décide si un QKeyEvent doit
// être inséré comme texte. Accepte l'imprimable — y compris AltGr et Alt+lettre/compose — et rejette les
// raccourcis Ctrl / Ctrl+Shift. Couvre ainsi les accents produits par une macro clavier (Alt + touche).
bool isTextInput(const QKeyEvent *e)
{
    const QString text = e->text();
    if (text.isEmpty())
        return false;
    const QChar c = text.at(0);
    if (c.category() == QChar::Other_Format)
        return true;
    const Qt::KeyboardModifiers mods = e->modifiers();
    if (mods == Qt::ControlModifier || mods == (Qt::ShiftModifier | Qt::ControlModifier))
        return false;
    return c.isPrint();
}
}

// ── Lexer du scratchpad (partagé par le highlighter ET la détection de spans) ──────────────────────────
namespace {
enum class Tok { Number, Op, Currency, Unit, ConvKw, DateKw, Ident, Space, Other };

struct Token {
    int start;
    int len;
    Tok kind;
};

const QSet<QString> &unitSet()
{
    static const QSet<QString> s = {
        "km", "m", "cm", "mm", "dm", "mi", "mile", "miles", "yd", "ft", "in", "inch", "inches",
        "kg", "g", "mg", "lb", "lbs", "oz", "t", "ton", "tonne",
        "h", "hr", "hrs", "hour", "hours", "min", "mins", "minute", "minutes",
        "s", "sec", "secs", "second", "seconds", "ms",
        "day", "days", "week", "weeks", "month", "months", "year", "years",
        // FR (unités de durée) — traduites vers l'EN avant qalc (cf. ScratchpadTile._massage)
        "jour", "jours", "semaine", "semaines", "mois", "an", "ans", "annee", "annees", "année", "années",
        "heure", "heures", "seconde", "secondes",
        "mph", "kmh", "kph",
        "l", "ml", "cl", "dl",
        "b", "kb", "mb", "gb", "tb", "kib", "mib", "gib",
        "w", "kw", "wh", "kwh", "j", "kj", "cal", "kcal",
        "hz", "khz", "mhz", "ghz",
        "pa", "kpa", "bar", "psi", "atm"
    };
    return s;
}
const QSet<QString> &convKwSet()
{
    // "to"/"into" (EN) et "en" (FR). « en » étant fréquent en prose FR, il n'ancre un span QUE s'il est
    // suivi d'une unité/devise (cf. computeBlockSpans) ; la traduction « en »→« to » se fait côté QML.
    static const QSet<QString> s = { "to", "into", "en" };
    return s;
}
const QSet<QString> &dateKwSet()
{
    static const QSet<QString> s = { "today", "tomorrow", "yesterday", "now",
                                     "aujourdhui", "demain", "hier", "maintenant" };
    return s;
}
const QSet<QString> &currencyCodeSet()
{
    static const QSet<QString> s = { "USD", "EUR", "GBP", "JPY", "CHF", "CAD", "AUD", "CNY", "NZD",
                                     "SEK", "NOK", "DKK", "RUB", "INR", "BRL", "KRW", "MXN", "ZAR",
                                     "HKD", "SGD", "PLN", "CZK", "TRY", "BTC", "ETH" };
    return s;
}

bool isOpChar(QChar c)
{
    static const QString ops = QStringLiteral("+-*/^()%=");
    return ops.contains(c);
}
bool isCurrencySymbol(QChar c)
{
    return c == u'$' || c == u'€' /*€*/ || c == u'£' /*£*/ || c == u'¥' /*¥*/;
}

QList<Token> tokenize(const QString &s)
{
    QList<Token> out;
    const int n = s.size();
    int i = 0;
    while (i < n) {
        const QChar c = s.at(i);
        if (c.isSpace()) {
            int j = i + 1;
            while (j < n && s.at(j).isSpace())
                ++j;
            out.append({ i, j - i, Tok::Space });
            i = j;
        } else if (c.isDigit()) {
            int j = i + 1;
            while (j < n && (s.at(j).isDigit()
                             || (s.at(j) == u'.' && j + 1 < n && s.at(j + 1).isDigit())))
                ++j;
            out.append({ i, j - i, Tok::Number });
            i = j;
        } else if (isCurrencySymbol(c)) {
            out.append({ i, 1, Tok::Currency });
            ++i;
        } else if (isOpChar(c)) {
            out.append({ i, 1, Tok::Op });
            ++i;
        } else if (c.isLetter()) {
            int j = i + 1;
            while (j < n && (s.at(j).isLetter() || s.at(j) == u'\'')) // apostrophe interne (aujourd'hui)
                ++j;
            const QString word = s.mid(i, j - i);
            const QString lw = QString(word).remove(u'\'').toLower();
            Tok k;
            if (unitSet().contains(lw))
                k = Tok::Unit;
            else if (convKwSet().contains(lw))
                k = Tok::ConvKw;
            else if (dateKwSet().contains(lw))
                k = Tok::DateKw;
            else if (currencyCodeSet().contains(word.toUpper()))
                k = Tok::Currency;
            else
                k = Tok::Ident;
            out.append({ i, j - i, k });
            i = j;
        } else {
            out.append({ i, 1, Tok::Other });
            ++i;
        }
    }
    return out;
}

struct Span {
    int start;          // colonne logique de début
    int end;            // colonne logique de fin (exclusive)
    bool isAssignment;
};

bool tokenIsCalc(const Token &t, const QString &logical, const QSet<QString> &vars)
{
    switch (t.kind) {
    case Tok::Number:
    case Tok::Op:
    case Tok::Currency:
    case Tok::Unit:
    case Tok::ConvKw:
    case Tok::DateKw:
        return true;
    case Tok::Ident:
        return vars.contains(logical.mid(t.start, t.len)); // un identifiant ne « compte » que s'il est une variable
    default:
        return false; // Space (glue, géré à part) / Other (casse le run)
    }
}

// Regroupe les tokens d'une ligne logique en spans calculables maximaux. Un span doit contenir une ANCRE :
// un opérateur, ou un mot-clé de conversion suivi d'une unité/devise → c'est le gate prose-vs-calcul.
QList<Span> groupSpans(const QList<Token> &toks, const QString &logical, const QSet<QString> &vars)
{
    QList<Span> spans;
    int runStart = -1; // index du 1er token calc du run courant
    int runLast = -1;  // index du dernier token calc du run courant

    auto flush = [&]() {
        if (runStart >= 0 && runLast >= 0) {
            bool hasOp = false;
            bool hasValidConv = false;
            bool startsAssign = false;
            for (int k = runStart; k <= runLast; ++k) {
                if (toks[k].kind == Tok::Op) {
                    hasOp = true;
                    if (logical.mid(toks[k].start, toks[k].len) == QLatin1String("=")
                        && toks[runStart].kind == Tok::Ident)
                        startsAssign = true;
                }
                if (toks[k].kind == Tok::ConvKw) {
                    int m = k + 1;
                    while (m <= runLast && toks[m].kind == Tok::Space)
                        ++m;
                    if (m <= runLast && (toks[m].kind == Tok::Unit || toks[m].kind == Tok::Currency))
                        hasValidConv = true;
                }
            }
            if (hasOp || hasValidConv) {
                const int s = toks[runStart].start;
                const int e = toks[runLast].start + toks[runLast].len;
                spans.append({ s, e, startsAssign });
            }
        }
        runStart = -1;
        runLast = -1;
    };

    for (int idx = 0; idx < toks.size(); ++idx) {
        const Token &t = toks[idx];
        if (tokenIsCalc(t, logical, vars)) {
            if (runStart < 0)
                runStart = idx;
            runLast = idx;
        } else if (t.kind == Tok::Space) {
            // glue : n'étend pas le run mais ne le casse pas
        } else {
            flush(); // Other ou identifiant inconnu → casse le run
        }
    }
    flush();
    return spans;
}

QList<Span> computeBlockSpans(const QString &logical, const QSet<QString> &vars)
{
    return groupSpans(tokenize(logical), logical, vars);
}

// Un token est-il à l'intérieur d'un des spans calculables ? (on ne colore QUE dans les spans, pas la prose)
bool tokenInSpans(const Token &t, const QList<Span> &spans)
{
    for (const Span &sp : spans)
        if (t.start >= sp.start && t.start + t.len <= sp.end)
            return true;
    return false;
}
} // namespace

// ── Highlighter : colore CHAQUE token d'un span par sa classe (chiffres / opérateurs / unités-mots) ────
class ScratchpadHighlighter : public QSyntaxHighlighter
{
public:
    explicit ScratchpadHighlighter(QTextDocument *doc) : QSyntaxHighlighter(doc) {}

    void setColors(const QColor &number, const QColor &op, const QColor &unit)
    {
        if (number == m_numberColor && op == m_operatorColor && unit == m_unitColor)
            return;
        m_numberColor = number;
        m_operatorColor = op;
        m_unitColor = unit;
        rehighlight();
    }
    void setVars(const QSet<QString> *vars) { m_vars = vars; }

protected:
    void highlightBlock(const QString &) override
    {
        const QTextBlock blk = currentBlock();
        const int blockStart = blk.position();
        // Texte LOGIQUE du bloc (fragments non-inlay) + map index_logique → position relative au bloc.
        QString logical;
        QList<int> map;
        for (QTextBlock::iterator it = blk.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid() || f.charFormat().boolProperty(InlayProperty))
                continue; // l'inlay (fantôme) n'est jamais recoloré ici
            const QString t = f.text();
            const int base = f.position() - blockStart;
            for (int j = 0; j < t.size(); ++j) {
                logical.append(t.at(j));
                map.append(base + j);
            }
        }
        if (logical.isEmpty())
            return;
        static const QSet<QString> empty;
        const QList<Token> toks = tokenize(logical);
        const QList<Span> spans = groupSpans(toks, logical, m_vars ? *m_vars : empty);

        for (const Token &t : toks) {
            if (!tokenInSpans(t, spans))
                continue;
            QColor col;
            switch (t.kind) {
            case Tok::Number:
            case Tok::Currency:
            case Tok::Ident: // variable (forcément connue puisque dans un span) → couleur des valeurs
                col = m_numberColor;
                break;
            case Tok::Op:
                col = m_operatorColor;
                break;
            case Tok::Unit:
            case Tok::ConvKw:
            case Tok::DateKw:
                col = m_unitColor;
                break;
            default:
                continue; // Space / Other : pas de coloration
            }
            QTextCharFormat fmt;
            fmt.setForeground(col);
            for (int li = t.start; li < t.start + t.len && li < map.size(); ++li)
                setFormat(map.at(li), 1, fmt);
        }
    }

private:
    QColor m_numberColor = QColor(Qt::cyan);
    QColor m_operatorColor = QColor(Qt::gray);
    QColor m_unitColor = QColor(Qt::green);
    const QSet<QString> *m_vars = nullptr;
};

// ── ScratchpadEdit ───────────────────────────────────────────────────────────

ScratchpadEdit::ScratchpadEdit(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    // Rendu CPU (QImage) : indépendant du contexte GL de la fenêtre → robuste au re-parentage du Panel
    // (même logique que le terminal en useFBORendering:false).
    setRenderTarget(QQuickPaintedItem::Image);
    setFlag(ItemAcceptsInputMethod, true);
    setAcceptedMouseButtons(Qt::AllButtons);
    setActiveFocusOnTab(true);

    m_doc = new QTextDocument(this);
    m_doc->setDocumentMargin(0);
    applyFont();

    m_cursor = QTextCursor(m_doc);

    m_highlighter = new ScratchpadHighlighter(m_doc);
    m_highlighter->setColors(m_numberColor, m_operatorColor, m_unitColor);
    m_highlighter->setVars(&m_knownVars);

    m_blink = new QTimer(this);
    m_blink->setInterval(530);
    connect(m_blink, &QTimer::timeout, this, [this]() {
        m_cursorOn = !m_cursorOn;
        update();
    });
    m_blink->start();
}

ScratchpadEdit::~ScratchpadEdit() = default;

void ScratchpadEdit::applyFont()
{
    QFont f(m_fontFamily);
    f.setPointSize(m_fontSize);
    if (m_doc)
        m_doc->setDefaultFont(f);
    update();
}

QString ScratchpadEdit::logicalText() const
{
    QString out;
    if (!m_doc)
        return out;
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid())
                continue;
            if (f.charFormat().boolProperty(InlayProperty))
                continue; // exclut les inlays du texte logique (= ce qu'on sauvegardera)
            out += f.text();
        }
        if (b.next().isValid())
            out += QLatin1Char('\n');
    }
    return out;
}

void ScratchpadEdit::forceRepaint()
{
    update();
}

// Texte d'une plage [start, end). withInlays=false → fantômes exclus (Ctrl+C « prose ») ; true → inclus
// (Ctrl+Shift+C « avec résultats »).
QString ScratchpadEdit::rangeText(int start, int end, bool withInlays) const
{
    QString out;
    if (!m_doc)
        return out;
    for (QTextBlock b = m_doc->findBlock(start); b.isValid() && b.position() < end; b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid())
                continue;
            if (f.charFormat().boolProperty(InlayProperty) && !withInlays)
                continue; // exclut le fantôme sauf en mode « avec résultats »
            const int fs = f.position();
            const int fe = f.position() + f.length();
            const int s = qMax(fs, start);
            const int en = qMin(fe, end);
            if (s < en)
                out += f.text().mid(s - fs, en - s);
        }
        // saut de ligne si la plage dépasse le séparateur de ce bloc
        const int blockSep = b.position() + b.length() - 1;
        if (blockSep < end && b.next().isValid())
            out += QLatin1Char('\n');
    }
    return out;
}

// Sélection, fantômes EXCLUS → ce que Ctrl+C envoie au presse-papier.
QString ScratchpadEdit::selectedLogicalText() const
{
    if (!m_doc || !m_cursor.hasSelection())
        return QString();
    return rangeText(m_cursor.selectionStart(), m_cursor.selectionEnd(), false);
}

void ScratchpadEdit::copyWithResults()
{
    if (!m_doc)
        return;
    const QString t = m_cursor.hasSelection()
        ? rangeText(m_cursor.selectionStart(), m_cursor.selectionEnd(), true)
        : rangeText(0, m_doc->characterCount() - 1, true); // sans sélection → tout le document
    if (!t.isEmpty())
        emit copyRequested(t);
}

void ScratchpadEdit::insertPlainText(const QString &text)
{
    if (text.isEmpty())
        return;
    QTextCharFormat plain;
    m_cursor.insertText(text, plain);
    afterEdit(true);
}

void ScratchpadEdit::commitUnicodeInput()
{
    const QString hex = m_unicodeHex;
    m_unicodeMode = false;
    m_unicodeHex.clear();
    bool ok = false;
    const uint cp = hex.toUInt(&ok, 16);
    if (!ok || cp == 0 || cp > 0x10FFFFu)
        return;
    const char32_t c = static_cast<char32_t>(cp);
    QTextCharFormat plain;
    m_cursor.insertText(QString::fromUcs4(&c, 1), plain);
    afterEdit(true);
}

// Ré-applique la couleur d'accent courante à tous les runs inlay (ils portent une couleur figée à
// l'insertion). Mutation undo-suppressed + garde de réentrance — modèle des futures (ré)applications
// d'inlays au Stage 3. Deux passes : on collecte d'abord les plages, puis on les recolore (modifier le
// format pendant l'itération des fragments invaliderait l'itérateur).
void ScratchpadEdit::recolorInlays()
{
    if (!m_doc || m_applyingInlays)
        return;
    QList<QPair<int, int>> ranges; // (position, longueur)
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (f.isValid() && f.charFormat().boolProperty(InlayProperty))
                ranges.append(qMakePair(f.position(), f.length()));
        }
    }
    if (ranges.isEmpty())
        return;

    m_applyingInlays = true;
    const bool undoWas = m_doc->isUndoRedoEnabled();
    m_doc->setUndoRedoEnabled(false);
    QTextCursor guard(m_doc);
    guard.beginEditBlock();
    for (const auto &r : ranges) {
        QTextCursor fc(m_doc);
        fc.setPosition(r.first);
        fc.setPosition(r.first + r.second, QTextCursor::KeepAnchor);
        QTextCharFormat fmt;
        fmt.setForeground(m_accentColor);
        fmt.setFontWeight(QFont::Bold); // résultat en gras → encore plus distinct
        fmt.setProperty(InlayProperty, true);
        fc.mergeCharFormat(fmt);
    }
    guard.endEditBlock();
    m_doc->setUndoRedoEnabled(undoWas);
    m_applyingInlays = false;
    update();
}

// ── Variables / spans / inlays / texte ─────────────────────────────────────────

void ScratchpadEdit::updateKnownVars()
{
    QSet<QString> vars;
    // Une assignation « nom = … » est détectée N'IMPORTE OÙ dans la ligne (pas seulement en début), pour
    // gérer un label devant (« budget, pommes = 3*1.20€ »). (?!=) évite de confondre avec « == ».
    static const QRegularExpression re(QStringLiteral("([\\p{L}_][\\p{L}\\p{N}_]*)\\s*=(?!=)"),
                                       QRegularExpression::UseUnicodePropertiesOption);
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next()) {
        QString logical;
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (f.isValid() && !f.charFormat().boolProperty(InlayProperty))
                logical += f.text();
        }
        QRegularExpressionMatchIterator it = re.globalMatch(logical);
        while (it.hasNext())
            vars.insert(it.next().captured(1));
    }
    if (vars != m_knownVars) {
        m_knownVars = vars;
        if (m_highlighter)
            m_highlighter->rehighlight(); // une variable (dé)définie change la coloration d'autres lignes
    }
}

QVariantList ScratchpadEdit::detectSpans() const
{
    QVariantList result;
    int blockNo = 0;
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next(), ++blockNo) {
        QString logical;
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (f.isValid() && !f.charFormat().boolProperty(InlayProperty))
                logical += f.text();
        }
        if (logical.isEmpty())
            continue;
        const QList<Span> spans = computeBlockSpans(logical, m_knownVars);
        for (const Span &sp : spans) {
            QVariantMap m;
            m.insert(QStringLiteral("block"), blockNo);
            m.insert(QStringLiteral("startCol"), sp.start);
            m.insert(QStringLiteral("endCol"), sp.end);
            m.insert(QStringLiteral("text"), logical.mid(sp.start, sp.end - sp.start));
            m.insert(QStringLiteral("isAssignment"), sp.isAssignment);
            result.append(m);
        }
    }
    return result;
}

void ScratchpadEdit::removeAllInlaysInternal()
{
    QList<QPair<int, int>> ranges;
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next())
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (f.isValid() && f.charFormat().boolProperty(InlayProperty))
                ranges.append(qMakePair(f.position(), f.length()));
        }
    std::sort(ranges.begin(), ranges.end(),
              [](const QPair<int, int> &a, const QPair<int, int> &b) { return a.first > b.first; });
    for (const auto &r : ranges) {
        QTextCursor c(m_doc);
        c.setPosition(r.first);
        c.setPosition(r.first + r.second, QTextCursor::KeepAnchor);
        c.removeSelectedText();
    }
}

void ScratchpadEdit::setInlays(const QVariantList &inlays)
{
    if (!m_doc)
        return;
    const int savedLogical = docToLogical(m_cursor.position());

    m_applyingInlays = true;
    const bool undoWas = m_doc->isUndoRedoEnabled();
    m_doc->setUndoRedoEnabled(false);
    QTextCursor guard(m_doc);
    guard.beginEditBlock();

    // 1. retirer les inlays existants → le document redevient purement logique
    removeAllInlaysInternal();

    // 2. positions absolues calculées sur le document logique propre
    struct Ins {
        int pos;
        QString text;
    };
    QList<Ins> list;
    for (const QVariant &v : inlays) {
        const QVariantMap m = v.toMap();
        const QString text = m.value(QStringLiteral("text")).toString();
        if (text.isEmpty())
            continue;
        const int blockNo = m.value(QStringLiteral("block")).toInt();
        const int col = m.value(QStringLiteral("col")).toInt();
        const QTextBlock b = m_doc->findBlockByNumber(blockNo);
        if (!b.isValid())
            continue;
        const int maxCol = b.length() - 1; // exclut le séparateur de bloc
        list.append({ b.position() + qBound(0, col, maxCol), text });
    }
    // 3. insérer du plus grand au plus petit → les positions basses restent valides
    std::sort(list.begin(), list.end(), [](const Ins &a, const Ins &b) { return a.pos > b.pos; });
    for (const Ins &ins : list) {
        QTextCursor c(m_doc);
        c.setPosition(qMin(ins.pos, m_doc->characterCount() - 1));
        QTextCharFormat fmt;
        fmt.setForeground(m_accentColor);
        fmt.setFontWeight(QFont::Bold); // résultat en gras → encore plus distinct
        fmt.setProperty(InlayProperty, true);
        c.insertText(ins.text, fmt);
    }

    guard.endEditBlock();
    m_doc->setUndoRedoEnabled(undoWas);
    m_applyingInlays = false;

    m_cursor.setPosition(logicalToDoc(savedLogical)); // préserve le curseur logique
    update();
}

void ScratchpadEdit::setText(const QString &t)
{
    if (!m_doc)
        return;
    m_doc->setPlainText(t); // remplace tout (et supprime de fait les inlays)
    m_cursor = QTextCursor(m_doc);
    m_cursor.movePosition(QTextCursor::End);
    updateKnownVars();
    if (m_highlighter)
        m_highlighter->rehighlight();
    update();
    emit textChanged();
}

int ScratchpadEdit::docToLogical(int docPos) const
{
    int logical = 0;
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid())
                continue;
            const int fs = f.position();
            const int fe = fs + f.length();
            if (docPos <= fs)
                return logical;
            if (!f.charFormat().boolProperty(InlayProperty))
                logical += (qMin(docPos, fe) - fs);
            if (docPos <= fe)
                return logical;
        }
        const int sep = b.position() + b.length() - 1; // séparateur de bloc
        if (b.next().isValid()) {
            if (docPos <= sep)
                return logical;
            logical += 1; // le saut de ligne est un caractère logique
        }
    }
    return logical;
}

int ScratchpadEdit::logicalToDoc(int logicalPos) const
{
    int logical = 0;
    int after = 0; // position juste APRÈS le dernier caractère logique vu (≠ fin du doc, qui serait après un inlay)
    for (QTextBlock b = m_doc->begin(); b.isValid(); b = b.next()) {
        for (QTextBlock::iterator it = b.begin(); !it.atEnd(); ++it) {
            const QTextFragment f = it.fragment();
            if (!f.isValid() || f.charFormat().boolProperty(InlayProperty))
                continue; // le curseur logique ne se pose jamais dans un inlay
            const int fs = f.position();
            for (int j = 0; j < f.length(); ++j) {
                if (logical == logicalPos)
                    return fs + j;
                ++logical;
                after = fs + j + 1;
            }
        }
        if (b.next().isValid()) {
            const int sep = b.position() + b.length() - 1;
            if (logical == logicalPos)
                return sep;
            ++logical;
            after = sep + 1;
        }
    }
    // logicalPos en fin de contenu logique → juste avant un éventuel inlay de fin de ligne (pas après).
    return after;
}

// ── Rendu ─────────────────────────────────────────────────────────────────────

void ScratchpadEdit::paint(QPainter *p)
{
    p->fillRect(QRectF(0, 0, width(), height()), m_bgColor);
    p->save();
    p->translate(m_padding, m_padding);

    QAbstractTextDocumentLayout::PaintContext ctx;
    ctx.palette.setColor(QPalette::Text, m_textColor);
    if (hasActiveFocus() && m_cursorOn)
        ctx.cursorPosition = m_cursor.position(); // dessine le caret à cette position

    if (m_cursor.hasSelection()) {
        QAbstractTextDocumentLayout::Selection sel;
        sel.cursor = m_cursor;
        QColor selBg = m_accentColor;
        selBg.setAlphaF(0.35);
        sel.format.setBackground(selBg);
        ctx.selections.append(sel);
    }

    if (m_doc && m_doc->documentLayout())
        m_doc->documentLayout()->draw(p, ctx);

    p->restore();
}

void ScratchpadEdit::geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry)
{
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (m_doc)
        m_doc->setTextWidth(qMax(0.0, newGeometry.width() - 2 * m_padding));
    update();
}

// ── Saut des inlays ────────────────────────────────────────────────────────────

bool ScratchpadEdit::isInlayChar(int i) const
{
    if (i < 0 || !m_doc)
        return false;
    const QTextBlock block = m_doc->findBlock(i);
    if (!block.isValid())
        return false;
    for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
        const QTextFragment f = it.fragment();
        if (!f.isValid())
            continue;
        if (i >= f.position() && i < f.position() + f.length())
            return f.charFormat().boolProperty(InlayProperty);
    }
    return false;
}

int ScratchpadEdit::runEndPos(int i) const
{
    const int last = m_doc->characterCount() - 1;
    int k = i;
    while (k < last && isInlayChar(k))
        ++k;
    return k;
}

int ScratchpadEdit::runStartPos(int i) const
{
    int k = i;
    while (k > 0 && isInlayChar(k - 1))
        --k;
    return k;
}

int ScratchpadEdit::skipInlayForward(int pos) const
{
    const int last = m_doc->characterCount() - 1;
    if (pos >= last)
        return last;
    if (isInlayChar(pos))
        return runEndPos(pos);
    return pos + 1;
}

int ScratchpadEdit::skipInlayBackward(int pos) const
{
    if (pos <= 0)
        return 0;
    if (isInlayChar(pos - 1))
        return runStartPos(pos - 1);
    return pos - 1;
}

// ── Entrée clavier / IME / souris ──────────────────────────────────────────────

void ScratchpadEdit::keyPressEvent(QKeyEvent *e)
{
    // --- Saisie Unicode hexadécimale (convention IBus/GTK : Ctrl+Shift+U, hex, puis Entrée/Espace) ---
    // Beaucoup de claviers programmables (QMK « Unicode Linux mode », ex. split Digma Defy) produisent les
    // accents ainsi. En surface layer-shell l'IME système ne compose pas → on l'implémente directement.
    // Détection des chiffres hex par KEYCODE (robuste même si Ctrl/Shift sont encore tenus pendant la saisie).
    if (!m_unicodeMode && e->key() == Qt::Key_U
        && (e->modifiers() & Qt::ControlModifier) && (e->modifiers() & Qt::ShiftModifier)) {
        m_unicodeMode = true;
        m_unicodeHex.clear();
        e->accept();
        return;
    }
    if (m_unicodeMode) {
        const int k = e->key();
        QChar hc;
        if (k >= Qt::Key_0 && k <= Qt::Key_9)
            hc = QChar(QLatin1Char(char('0' + (k - Qt::Key_0))));
        else if (k >= Qt::Key_A && k <= Qt::Key_F)
            hc = QChar(QLatin1Char(char('a' + (k - Qt::Key_A))));
        if (!hc.isNull()) {
            m_unicodeHex += hc;
            e->accept();
            return;
        }
        if (k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Space || k == Qt::Key_Tab) {
            commitUnicodeInput();
            e->accept();
            return;
        }
        if (k == Qt::Key_Escape) {
            m_unicodeMode = false;
            m_unicodeHex.clear();
            e->accept();
            return;
        }
        commitUnicodeInput(); // toute autre touche : on valide l'accent, puis la touche suit son cours
    }

    const int pos = m_cursor.position();

    if (e->matches(QKeySequence::MoveToNextChar)) {
        m_cursor.setPosition(skipInlayForward(pos));
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::MoveToPreviousChar)) {
        m_cursor.setPosition(skipInlayBackward(pos));
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::MoveToNextLine)) {
        m_cursor.movePosition(QTextCursor::Down);
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::MoveToPreviousLine)) {
        m_cursor.movePosition(QTextCursor::Up);
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::MoveToStartOfLine)) {
        m_cursor.movePosition(QTextCursor::StartOfLine);
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::MoveToEndOfLine)) {
        m_cursor.movePosition(QTextCursor::EndOfLine);
        afterEdit(false);
        e->accept();
        return;
    }

    // --- déplacements AVEC sélection (Shift) ---
    if (e->matches(QKeySequence::SelectNextChar)) {
        m_cursor.setPosition(skipInlayForward(pos), QTextCursor::KeepAnchor);
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::SelectPreviousChar)) {
        m_cursor.setPosition(skipInlayBackward(pos), QTextCursor::KeepAnchor);
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::SelectNextLine)) {
        m_cursor.movePosition(QTextCursor::Down, QTextCursor::KeepAnchor);
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::SelectPreviousLine)) {
        m_cursor.movePosition(QTextCursor::Up, QTextCursor::KeepAnchor);
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::SelectStartOfLine)) {
        m_cursor.movePosition(QTextCursor::StartOfLine, QTextCursor::KeepAnchor);
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::SelectEndOfLine)) {
        m_cursor.movePosition(QTextCursor::EndOfLine, QTextCursor::KeepAnchor);
        afterEdit(false);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::SelectAll)) {
        m_cursor.movePosition(QTextCursor::Start);
        m_cursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
        afterEdit(false);
        e->accept();
        return;
    }

    // --- presse-papier (routé vers wl-copy / wl-paste par la tuile) ---
    // Copier AVEC les résultats (Ctrl+Shift+C) ; sans sélection → tout le document.
    if (e->key() == Qt::Key_C
        && (e->modifiers() & Qt::ControlModifier) && (e->modifiers() & Qt::ShiftModifier)) {
        copyWithResults();
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::Copy)) {
        const QString sel = selectedLogicalText();
        if (!sel.isEmpty())
            emit copyRequested(sel);
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::Cut)) {
        const QString sel = selectedLogicalText();
        if (!sel.isEmpty()) {
            emit copyRequested(sel);
            m_cursor.removeSelectedText();
            afterEdit(true);
        }
        e->accept();
        return;
    }
    if (e->matches(QKeySequence::Paste)) {
        emit pasteRequested();
        e->accept();
        return;
    }

    if (e->key() == Qt::Key_Backspace) {
        // Sans sélection : si un inlay (fantôme) est juste avant le curseur, on le SAUTE et on supprime le
        // caractère du calcul situé devant lui (l'inlay n'est jamais éditable, il se régénère).
        if (!m_cursor.hasSelection()) {
            const int pos = m_cursor.position();
            if (pos > 0 && isInlayChar(pos - 1))
                m_cursor.setPosition(runStartPos(pos - 1));
        }
        m_cursor.deletePreviousChar();
        afterEdit(true);
        e->accept();
        return;
    }
    if (e->key() == Qt::Key_Delete) {
        if (!m_cursor.hasSelection()) {
            const int pos = m_cursor.position();
            if (isInlayChar(pos))
                m_cursor.setPosition(runEndPos(pos)); // saute l'inlay → supprime le caractère après
        }
        m_cursor.deleteChar();
        afterEdit(true);
        e->accept();
        return;
    }
    if (e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) {
        QTextCharFormat plain;
        m_cursor.insertText(QStringLiteral("\n"), plain);
        afterEdit(true);
        e->accept();
        return;
    }
    // Insertion de texte : QInputControl::isAcceptableInput gère correctement AltGr / compose (et rejette
    // les raccourcis Ctrl/Alt). Couvre notamment les accents produits par une macro clavier (claviers sans
    // touche accent dédiée), là où un simple filtre anti-Alt les bloquait.
    if (isTextInput(e)) {
        // Format vierge : empêche le texte saisi juste après un inlay d'hériter du tag InlayProperty.
        QTextCharFormat plain;
        m_cursor.insertText(e->text(), plain);
        afterEdit(true);
        e->accept();
        return;
    }
    QQuickPaintedItem::keyPressEvent(e);
}

void ScratchpadEdit::inputMethodEvent(QInputMethodEvent *e)
{
    // Retire le pré-édit (compose en cours) précédemment inséré, avant d'appliquer commit/nouveau preedit.
    if (m_preeditLength > 0 && m_preeditStart >= 0) {
        QTextCursor c(m_doc);
        c.setPosition(qMin(m_preeditStart, m_doc->characterCount() - 1));
        c.setPosition(qMin(m_preeditStart + m_preeditLength, m_doc->characterCount() - 1), QTextCursor::KeepAnchor);
        c.removeSelectedText();
        m_cursor.setPosition(c.position());
    }
    m_preeditStart = -1;
    m_preeditLength = 0;

    if (!e->commitString().isEmpty()) {
        QTextCharFormat plain;
        m_cursor.insertText(e->commitString(), plain);
    }

    const QString pre = e->preeditString();
    if (!pre.isEmpty()) {
        m_preeditStart = m_cursor.position();
        QTextCharFormat fmt;
        fmt.setFontUnderline(true); // souligné = texte de compose non encore validé
        QTextCursor c(m_doc);
        c.setPosition(m_preeditStart);
        c.insertText(pre, fmt);
        m_preeditLength = pre.length();
        // Curseur principal laissé au début du preedit (suffisant pour la compose).
    }

    afterEdit(true);
    e->accept();
}

QVariant ScratchpadEdit::inputMethodQuery(Qt::InputMethodQuery query) const
{
    switch (query) {
    case Qt::ImEnabled:
        return true;
    case Qt::ImCursorRectangle:
        return cursorRect();
    case Qt::ImFont:
        return m_doc ? m_doc->defaultFont() : QFont();
    case Qt::ImCursorPosition:
        return m_cursor.positionInBlock();
    case Qt::ImSurroundingText:
        return m_cursor.block().text();
    case Qt::ImAnchorPosition:
        return m_cursor.anchor() - m_cursor.block().position();
    case Qt::ImCurrentSelection:
        return QString();
    default:
        return QQuickPaintedItem::inputMethodQuery(query);
    }
}

void ScratchpadEdit::mousePressEvent(QMouseEvent *e)
{
    forceActiveFocus();
    int pos = positionAt(e->position());
    if (pos >= 0) {
        if (isInlayChar(pos))
            pos = runStartPos(pos); // ne jamais poser le curseur DANS un inlay
        m_cursor.setPosition(pos);  // MoveAnchor → réinitialise la sélection
    }
    m_selecting = true;
    m_cursorOn = true;
    if (m_blink)
        m_blink->start();
    updateInputMethod(Qt::ImCursorRectangle | Qt::ImCursorPosition);
    update();
    e->accept();
}

void ScratchpadEdit::mouseMoveEvent(QMouseEvent *e)
{
    if (!m_selecting) {
        e->ignore();
        return;
    }
    int pos = positionAt(e->position());
    if (pos >= 0) {
        if (isInlayChar(pos))
            pos = runStartPos(pos);
        m_cursor.setPosition(pos, QTextCursor::KeepAnchor); // étend la sélection
    }
    update();
    e->accept();
}

void ScratchpadEdit::mouseReleaseEvent(QMouseEvent *e)
{
    m_selecting = false;
    e->accept();
}

void ScratchpadEdit::focusInEvent(QFocusEvent *e)
{
    QQuickPaintedItem::focusInEvent(e);
    m_cursorOn = true;
    if (m_blink)
        m_blink->start();
    update();
}

void ScratchpadEdit::focusOutEvent(QFocusEvent *e)
{
    QQuickPaintedItem::focusOutEvent(e);
    if (m_blink)
        m_blink->stop();
    m_cursorOn = false;
    update();
}

// ── Helpers ────────────────────────────────────────────────────────────────────

void ScratchpadEdit::afterEdit(bool contentChanged)
{
    m_cursorOn = true;
    if (m_blink)
        m_blink->start();
    if (contentChanged)
        updateKnownVars(); // peut déclencher un rehighlight global si l'ensemble des variables change
    updateInputMethod(Qt::ImCursorRectangle | Qt::ImCursorPosition | Qt::ImSurroundingText);
    update();
    if (contentChanged)
        emit textChanged();
}

QRectF ScratchpadEdit::cursorRect() const
{
    if (!m_doc)
        return QRectF();
    const QTextBlock block = m_cursor.block();
    if (!block.isValid())
        return QRectF();
    QTextLayout *layout = block.layout();
    const int posInBlock = m_cursor.position() - block.position();
    const QRectF blockRect = m_doc->documentLayout()->blockBoundingRect(block);
    QRectF r(blockRect.left(), blockRect.top(), 1.0, m_doc->defaultFont().pointSizeF());
    if (layout && layout->lineCount() > 0) {
        const QTextLine line = layout->lineForTextPosition(posInBlock);
        if (line.isValid()) {
            const qreal x = line.cursorToX(posInBlock);
            r = QRectF(blockRect.left() + x, blockRect.top() + line.y(), 1.0, line.height());
        }
    }
    r.translate(m_padding, m_padding);
    return r;
}

int ScratchpadEdit::positionAt(const QPointF &point) const
{
    if (!m_doc)
        return -1;
    const QPointF p = point - QPointF(m_padding, m_padding);
    return m_doc->documentLayout()->hitTest(p, Qt::FuzzyHit);
}

// ── Setters ────────────────────────────────────────────────────────────────────

void ScratchpadEdit::setBgColor(const QColor &c)
{
    if (c == m_bgColor)
        return;
    m_bgColor = c;
    emit bgColorChanged();
    update();
}

void ScratchpadEdit::setTextColor(const QColor &c)
{
    if (c == m_textColor)
        return;
    m_textColor = c;
    emit textColorChanged();
    update();
}

void ScratchpadEdit::setAccentColor(const QColor &c)
{
    if (c == m_accentColor)
        return;
    m_accentColor = c;
    recolorInlays();   // les runs inlay (résultats) portent une couleur figée → re-appliquer la couleur courante
    emit accentColorChanged();
    update();
}

void ScratchpadEdit::setNumberColor(const QColor &c)
{
    if (c == m_numberColor)
        return;
    m_numberColor = c;
    if (m_highlighter)
        m_highlighter->setColors(m_numberColor, m_operatorColor, m_unitColor);
    emit numberColorChanged();
}

void ScratchpadEdit::setOperatorColor(const QColor &c)
{
    if (c == m_operatorColor)
        return;
    m_operatorColor = c;
    if (m_highlighter)
        m_highlighter->setColors(m_numberColor, m_operatorColor, m_unitColor);
    emit operatorColorChanged();
}

void ScratchpadEdit::setUnitColor(const QColor &c)
{
    if (c == m_unitColor)
        return;
    m_unitColor = c;
    if (m_highlighter)
        m_highlighter->setColors(m_numberColor, m_operatorColor, m_unitColor);
    emit unitColorChanged();
}

void ScratchpadEdit::setDimColor(const QColor &c)
{
    if (c == m_dimColor)
        return;
    m_dimColor = c;
    emit dimColorChanged();
    update();
}

void ScratchpadEdit::setFontSize(int s)
{
    if (s == m_fontSize || s <= 0)
        return;
    m_fontSize = s;
    applyFont();
    emit fontSizeChanged();
}

void ScratchpadEdit::setFontFamily(const QString &f)
{
    if (f == m_fontFamily)
        return;
    m_fontFamily = f;
    applyFont();
    emit fontFamilyChanged();
}
