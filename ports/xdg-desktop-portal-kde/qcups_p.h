#pragma once
#include <QDateTime>
#include <QPrintEngine>
#include <QPrinter>

#define PPK_CupsOptions QPrintEngine::PrintEnginePropertyKey(0xfe00)

struct QCUPSSupport {
	enum PageSet { AllPages, OddPages, EvenPages };
	enum PagesPerSheet { OnePagePerSheet, TwoPagesPerSheet, FourPagesPerSheet, SixPagesPerSheet, NinePagesPerSheet, SixteenPagesPerSheet };
	enum PagesPerSheetLayout {
		LeftToRightTopToBottom,
		LeftToRightBottomToTop,
		RightToLeftTopToBottom,
		RightToLeftBottomToTop,
		BottomToTopLeftToRight,
		BottomToTopRightToLeft,
		TopToBottomLeftToRight,
		TopToBottomRightToLeft
	};
	static void setPageSet(QPrinter *, PageSet) {}
	static void setPagesPerSheetLayout(QPrinter *, PagesPerSheet, PagesPerSheetLayout) {}
};
