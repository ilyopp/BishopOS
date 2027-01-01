#include "bishoplock.h"

#include <QPainter>
#include <QQuickWindow>

extern "C" {
int bishop_lock_draw(unsigned int *px, int w, int h, int dots, int ask, int wrong, int caps, int over, int open);
int bishop_lock_news(void);
int bishop_lock_over(double w, double h, double x, double y);
int bishop_lock_open(void);
}

static QList<BishopLock *> pages;

BishopLock::BishopLock(QQuickItem *parent)
	: QQuickPaintedItem(parent)
{
	setOpaquePainting(true);
	m_frame.setSingleShot(true);
	m_frame.setInterval(16);
	connect(&m_frame, &QTimer::timeout, this, &BishopLock::draw);
	connect(this, &BishopLock::changed, this, &BishopLock::draw);
	static QTimer *news = [] {
		auto timer = new QTimer(qApp);
		QObject::connect(timer, &QTimer::timeout, timer, [] {
			if (bishop_lock_news())
				for (auto page : std::as_const(pages))
					page->draw();
		});
		timer->start(2000);
		return timer;
	}();
	Q_UNUSED(news)
	pages << this;
	connect(this, &QObject::destroyed, qApp, [this] {
		pages.removeOne(this);
	});
}

void BishopLock::draw()
{
	polish();
	update();
}

void BishopLock::geometryChange(const QRectF &now, const QRectF &before)
{
	QQuickPaintedItem::geometryChange(now, before);
	draw();
}

void BishopLock::updatePolish()
{
	const qreal ratio = window() ? window()->effectiveDevicePixelRatio() : 1;
	const QSize size(qRound(width() * ratio), qRound(height() * ratio));
	if (size.isEmpty())
		return;
	if (m_image.size() != size)
		m_image = QImage(size, QImage::Format_RGB32);
	if (bishop_lock_draw(reinterpret_cast<unsigned int *>(m_image.bits()), size.width(), size.height(), m_dots, m_ask, m_wrong, m_caps, m_over, open()))
		m_frame.start();
}

void BishopLock::paint(QPainter *painter)
{
	painter->drawImage(QRectF(0, 0, width(), height()), m_image);
}

bool BishopLock::open() const
{
	static const bool open = bishop_lock_open();
	return open;
}

bool BishopLock::arrow(qreal x, qreal y) const
{
	return bishop_lock_over(width(), height(), x, y);
}
