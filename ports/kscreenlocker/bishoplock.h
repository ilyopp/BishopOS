#pragma once

#include <QImage>
#include <QQuickPaintedItem>
#include <QTimer>
#include <qqmlregistration.h>

class BishopLock : public QQuickPaintedItem
{
	Q_OBJECT
	QML_ELEMENT
	Q_PROPERTY(int dots MEMBER m_dots NOTIFY changed)
	Q_PROPERTY(bool ask MEMBER m_ask NOTIFY changed)
	Q_PROPERTY(bool wrong MEMBER m_wrong NOTIFY changed)
	Q_PROPERTY(bool caps MEMBER m_caps NOTIFY changed)
	Q_PROPERTY(bool over MEMBER m_over NOTIFY changed)
	Q_PROPERTY(bool open READ open CONSTANT)

public:
	explicit BishopLock(QQuickItem *parent = nullptr);
	void paint(QPainter *painter) override;
	bool open() const;
	Q_INVOKABLE bool arrow(qreal x, qreal y) const;

Q_SIGNALS:
	void changed();

protected:
	void updatePolish() override;
	void geometryChange(const QRectF &now, const QRectF &before) override;

private:
	void draw();
	QImage m_image;
	QTimer m_frame;
	int m_dots = 0;
	bool m_ask = false, m_wrong = false, m_caps = false, m_over = false;
};
