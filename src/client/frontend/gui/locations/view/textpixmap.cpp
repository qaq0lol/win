#include "textpixmap.h"

#include <QtMath>

#include "utils/ws_assert.h"

namespace gui_locations {

TextPixmap::TextPixmap(const QString &text, const QFont &font, qreal devicePixelRatio) : text_(text)
{
    if (!text.isEmpty())
    {
        QFontMetrics fm(font);
        const int textWidth = fm.horizontalAdvance(text);
        const int textHeight = fm.height();
        QPixmap pixmap(qCeil(textWidth * devicePixelRatio), qCeil(textHeight * devicePixelRatio));
        pixmap.setDevicePixelRatio(devicePixelRatio);
        pixmap.fill(Qt::transparent);
        {
            QPainter painter(&pixmap);
            painter.setPen(Qt::white);      // for current needs, we use only white color
            painter.setFont(font);
            painter.drawText(QRect(0, 0, textWidth, textHeight), Qt::AlignLeft | Qt::AlignVCenter, text);
        }
        pixmap_ = IndependentPixmap(pixmap);
    }
}

void TextPixmaps::add(int id, const QString &text, const QFont &font, qreal devicePixelRatio)
{
    WS_ASSERT(!pixmaps_.contains(id));
    pixmaps_[id] = TextPixmap(text, font, devicePixelRatio);
}

void TextPixmaps::updateIfTextChanged(int id, const QString &text, const QFont &font, qreal devicePixelRatio)
{
    WS_ASSERT(pixmaps_.contains(id));
    auto it = pixmaps_.find(id);
    if (it != pixmaps_.end())
    {
        if (it.value().text() != text)
        {
            pixmaps_[id] = TextPixmap(text, font, devicePixelRatio);
        }
    }
}

IndependentPixmap TextPixmaps::pixmap(int id) const
{
    WS_ASSERT(pixmaps_.contains(id));
    return pixmaps_[id].pixmap();
}

} // namespace gui_locations
