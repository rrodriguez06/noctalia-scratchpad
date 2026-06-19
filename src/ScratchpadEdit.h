#ifndef SCRATCHPADEDIT_H
#define SCRATCHPADEDIT_H

#include <QQuickPaintedItem>
#include <QColor>
#include <QSet>
#include <QString>
#include <QTextCursor>
#include <QVariantList>

class QTextDocument;
class QTimer;
class ScratchpadHighlighter;

// Éditeur de texte custom (rendu CPU) pour la tab « scratchpad computationnel » du Noctalia Deck.
//
// STAGE 0 (prototype de dé-risquage) : prouver, dans le contexte layer-shell/re-parentage du deck, que
//   - un QQuickPaintedItem prend le focus clavier, gère la frappe et l'IME (accents FR),
//   - on peut injecter un « inlay » (texte fantôme coloré) EN MILIEU DE LIGNE qui POUSSE la prose suivante,
//   - le curseur SAUTE cet inlay,
//   - et que tout repeint correctement après re-parentage (refresh()).
// Le moteur qalc, le tokenizer et l'API setInlays() complète viennent aux stages suivants.
class ScratchpadEdit : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(QColor bgColor READ bgColor WRITE setBgColor NOTIFY bgColorChanged)
    Q_PROPERTY(QColor textColor READ textColor WRITE setTextColor NOTIFY textColorChanged)
    Q_PROPERTY(QColor accentColor READ accentColor WRITE setAccentColor NOTIFY accentColorChanged) // = couleur du RÉSULTAT (inlay)
    Q_PROPERTY(QColor dimColor READ dimColor WRITE setDimColor NOTIFY dimColorChanged)
    // Coloration par classe de token (lisibilité) :
    Q_PROPERTY(QColor numberColor READ numberColor WRITE setNumberColor NOTIFY numberColorChanged)     // chiffres / devises / variables
    Q_PROPERTY(QColor operatorColor READ operatorColor WRITE setOperatorColor NOTIFY operatorColorChanged) // + - * / ^ ( ) % =
    Q_PROPERTY(QColor unitColor READ unitColor WRITE setUnitColor NOTIFY unitColorChanged)             // unités / mots-clés (to, en, today…)
    Q_PROPERTY(int fontSize READ fontSize WRITE setFontSize NOTIFY fontSizeChanged)
    Q_PROPERTY(QString fontFamily READ fontFamily WRITE setFontFamily NOTIFY fontFamilyChanged)
    // Texte LOGIQUE (inlays exclus) : lecture pour sauvegarde, écriture pour chargement.
    Q_PROPERTY(QString text READ logicalText WRITE setText NOTIFY textChanged)

public:
    explicit ScratchpadEdit(QQuickItem *parent = nullptr);
    ~ScratchpadEdit() override;

    void paint(QPainter *painter) override;

    QColor bgColor() const { return m_bgColor; }
    void setBgColor(const QColor &c);
    QColor textColor() const { return m_textColor; }
    void setTextColor(const QColor &c);
    QColor accentColor() const { return m_accentColor; }
    void setAccentColor(const QColor &c);
    QColor dimColor() const { return m_dimColor; }
    void setDimColor(const QColor &c);
    QColor numberColor() const { return m_numberColor; }
    void setNumberColor(const QColor &c);
    QColor operatorColor() const { return m_operatorColor; }
    void setOperatorColor(const QColor &c);
    QColor unitColor() const { return m_unitColor; }
    void setUnitColor(const QColor &c);
    int fontSize() const { return m_fontSize; }
    void setFontSize(int s);
    QString fontFamily() const { return m_fontFamily; }
    void setFontFamily(const QString &f);

    // Texte « logique » (inlays/fantômes exclus) — lu pour la sauvegarde.
    Q_INVOKABLE QString logicalText() const;

    // Force un re-dessin complet (appelé par refresh() de la tuile après re-parentage du Panel).
    // update() de QQuickItem n'est pas invocable depuis QML → on l'expose explicitement.
    Q_INVOKABLE void forceRepaint();

    // Insère du texte au curseur (utilisé par le coller : la tuile lit wl-paste puis appelle ceci).
    Q_INVOKABLE void insertPlainText(const QString &text);

    // Copie le texte AVEC les résultats (inlays inclus). Sans sélection → tout le document. Émet
    // copyRequested → la tuile route vers wl-copy. (Le Ctrl+C normal copie la prose seule.)
    Q_INVOKABLE void copyWithResults();

    // Détecte les spans calculables (coords LOGIQUES) → la tuile les passe à qalc puis appelle setInlays.
    // Chaque entrée : { block, startCol, endCol, text, isAssignment }.
    Q_INVOKABLE QVariantList detectSpans() const;
    // Pose les inlays (fantômes) : liste de { block, col, text } en coords logiques. Undo-suppressed,
    // re-dérivés à zéro à chaque appel ; le curseur logique de l'utilisateur est préservé.
    Q_INVOKABLE void setInlays(const QVariantList &inlays);
    // Remplace tout le contenu (sans inlays). Setter de la propriété `text` (chargement depuis disque).
    void setText(const QString &t);

signals:
    void bgColorChanged();
    void textColorChanged();
    void accentColorChanged();
    void dimColorChanged();
    void numberColorChanged();
    void operatorColorChanged();
    void unitColorChanged();
    void fontSizeChanged();
    void fontFamilyChanged();
    void textChanged();
    // Copie : QClipboard est inerte en surface layer-shell → la tuile route vers wl-copy.
    void copyRequested(const QString &text);
    void pasteRequested();

protected:
    void keyPressEvent(QKeyEvent *e) override;
    void inputMethodEvent(QInputMethodEvent *e) override;
    QVariant inputMethodQuery(Qt::InputMethodQuery query) const override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *e) override;
    void focusInEvent(QFocusEvent *e) override;
    void focusOutEvent(QFocusEvent *e) override;
    void geometryChange(const QRectF &newGeometry, const QRectF &oldGeometry) override;

private:
    void applyFont();
    void afterEdit(bool contentChanged);
    void recolorInlays();                         // ré-applique la couleur d'accent aux runs inlay (sur thème)
    void commitUnicodeInput();                    // valide l'accumulateur hex (saisie Unicode Ctrl+Shift+U)
    QString selectedLogicalText() const;          // texte de la sélection, inlays (fantômes) EXCLUS
    QString rangeText(int start, int end, bool withInlays) const; // texte d'une plage, inlays inclus ou non
    void removeAllInlaysInternal();               // retire tous les runs inlay (appelé sous bloc undo-suppressed)
    void updateKnownVars();                       // recalcule l'ensemble des variables assignées (LHS de `nom = …`)
    int docToLogical(int docPos) const;           // position document → position logique (inlays exclus)
    int logicalToDoc(int logicalPos) const;       // position logique → position document
    QRectF cursorRect() const;
    int positionAt(const QPointF &point) const;
    bool isInlayChar(int charIndex) const;        // le caractère [i, i+1) appartient-il à un inlay ?
    int runStartPos(int charIndex) const;         // position de début du run d'inlay contenant le char i
    int runEndPos(int charIndex) const;           // position de fin (exclusive) de ce run
    int skipInlayForward(int pos) const;          // déplacement curseur → droite, en sautant les inlays
    int skipInlayBackward(int pos) const;         // déplacement curseur ← gauche, en sautant les inlays

    QTextDocument *m_doc = nullptr;
    ScratchpadHighlighter *m_highlighter = nullptr;
    QTextCursor m_cursor;
    QTimer *m_blink = nullptr;
    bool m_cursorOn = true;
    bool m_selecting = false;                     // drag souris en cours
    bool m_applyingInlays = false;                // garde de réentrance (mutations d'inlays undo-suppressed)
    int m_preeditStart = -1;                      // suivi du texte de pré-édition IME (compose)
    int m_preeditLength = 0;
    bool m_unicodeMode = false;                   // saisie Unicode hex en cours (Ctrl+Shift+U …)
    QString m_unicodeHex;                         // chiffres hex accumulés
    QSet<QString> m_knownVars;                    // variables assignées (partagé avec le highlighter)
    qreal m_padding = 8.0;

    QColor m_bgColor = QColor(0x1e, 0x1e, 0x2e);
    QColor m_textColor = QColor(0xcd, 0xd6, 0xf4);
    QColor m_accentColor = QColor(0x89, 0xb4, 0xfa); // RÉSULTAT (inlay)
    QColor m_dimColor = QColor(0x6c, 0x70, 0x86);
    QColor m_numberColor = QColor(0xf9, 0xe2, 0xaf);   // chiffres / devises / variables
    QColor m_operatorColor = QColor(0x6c, 0x70, 0x86); // opérateurs (atténués)
    QColor m_unitColor = QColor(0xa6, 0xe3, 0xa1);     // unités / mots-clés
    int m_fontSize = 12;
    QString m_fontFamily = QStringLiteral("monospace");
};

#endif // SCRATCHPADEDIT_H
