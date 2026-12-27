#pragma once
#include <string>
#include <vector>

namespace tesseract {
enum PageSegMode { PSM_AUTO };
enum PageIteratorLevel { RIL_TEXTLINE };
}

struct TessResultIterator {
	char *GetUTF8Text(tesseract::PageIteratorLevel) { return nullptr; }
	bool Next(tesseract::PageIteratorLevel) { return false; }
};

struct TessBaseAPI {
	int Init(const char *, const char *) { return -1; }
	void End() {}
	const char *GetDatapath() { return nullptr; }
	void SetPageSegMode(tesseract::PageSegMode) {}
	void GetAvailableLanguagesAsVector(std::vector<std::string> *) {}
	void SetImage(const unsigned char *, int, int, int, int) {}
	int Recognize(void *) { return -1; }
	TessResultIterator *GetIterator() { return nullptr; }
};
