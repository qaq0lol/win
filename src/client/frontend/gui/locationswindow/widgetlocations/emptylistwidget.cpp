#include "emptylistwidget.h"

#include <QFontMetrics>
#include <QPainter>
#include <QResizeEvent>

#include "graphicresources/fontmanager.h"
#include "graphicresources/imageresourcessvg.h"
#include "dpiscalemanager.h"
#include "commongraphics/commongraphics.h"
#include "utils/ws_assert.h"

namespace GuiLocations {

EmptyListWidget::EmptyListWidget(QWidget *parent) : QWidget(parent),
    textWidth_(0),
    textHeight_(0),
    button_(nullptr)
{
}

void EmptyListWidget::setText(const QString &text, int width)
{
    text_ = text;
    textWidth_ = width;
    updateTextHeight();
    updateButtonPos();
    update();
}

void EmptyListWidget::setIcon(const QString &icon)
{
    icon_ = icon;
    update();
}

void EmptyListWidget::setButton(const QString &buttonText)
{
    if (buttonText.isEmpty()) {
        delete button_;
        button_ = nullptr;
    } else if (button_ != nullptr) {
        button_->setText(buttonText);
        updateButtonPos();
    } else {
        button_ = new CommonWidgets::TextButtonWidget(buttonText, this);
        button_->setFont(FontDescr(15, QFont::DemiBold));
        connect(button_, &CommonWidgets::TextButtonWidget::clicked, this, [this]() {
            emit clicked();
        });
        updateButtonPos();
        button_->show();
    }
    update();
}

void EmptyListWidget::updateScaling()
{
    updateTextHeight();
    if (button_) {
        button_->setFont(FontDescr(15, QFont::DemiBold));
    }
    updateButtonPos();
    update();
}

void EmptyListWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateTextHeight();
    updateButtonPos();
}

void EmptyListWidget::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)

    QPainter painter(this);
    QRect bkgd(0,0,geometry().width(), geometry().height());
    painter.fillRect(bkgd, FontManager::instance().getMidnightColor());

    const int kNoButtonOffset = (button_ == nullptr) ? 16*G_SCALE : 0;

    if (!text_.isEmpty()) {
        painter.save();
        QFont font = FontManager::instance().getFont(15, QFont::Normal);
        painter.setFont(font);
        painter.setPen(Qt::white);
        painter.setOpacity(0.5);
        const int wide = textWidth_ ? static_cast<int>(textWidth_ * G_SCALE) :
            CommonGraphics::textWidth(text_, font);
        QRect rc((width() - wide) / 2, height() / 2 - textHeight_ / 2 - 16*G_SCALE + kNoButtonOffset,
                 wide, height());
        painter.drawText(rc, Qt::AlignHCenter | Qt::TextWordWrap, text_);
        painter.restore();
    }

    if (!icon_.isEmpty()) {
        QSharedPointer<IndependentPixmap> pixmap = ImageResourcesSvg::instance().getIndependentPixmap(icon_);
        if (pixmap) {
            const int iconY = height() / 2 - textHeight_ / 2 - 64*G_SCALE + kNoButtonOffset;
            pixmap->draw(width() / 2 - 16*G_SCALE, iconY, &painter);
        }
    }
}

void EmptyListWidget::updateTextHeight()
{
    if (text_.isEmpty()) {
        textHeight_ = 0;
        return;
    }

    QFont font = FontManager::instance().getFont(15, QFont::Normal);
    const int wide = textWidth_ ? static_cast<int>(textWidth_ * G_SCALE) :
        CommonGraphics::textWidth(text_, font);
    QFontMetrics fm(font);
    QRect rcb = fm.boundingRect(QRect(0, 0, wide, height() > 0 ? height() : 10000),
                                Qt::AlignHCenter | Qt::TextWordWrap, text_);
    textHeight_ = rcb.height();
}

void EmptyListWidget::updateButtonPos()
{
    if (!button_)
        return;

    const auto sizeHint = button_->sizeHint();
    const int xpos = (width() - sizeHint.width()) / 2;
    const int ypos = height() / 2 + textHeight_ / 2;
    button_->setGeometry(xpos, ypos, sizeHint.width(), sizeHint.height());
}

} // namespace GuiLocations
