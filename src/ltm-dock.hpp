// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <QPointer>
#include <QWidget>

#include <string>

class QLabel;
class QStackedWidget;
class QTimer;
struct QCef;

// The dock "NestrisLTM": NestrisLTM's own page (/obs/dock) in a browser panel,
// or a plain hint while there is no connection.
class LtmDock : public QWidget {
	Q_OBJECT

public:
	explicit LtmDock(QWidget *parent = nullptr);

	void statusChanged();
	void openTicket(const std::string &ticket);
	// Close the browser while OBS' browser module is still alive.
	void shutdown();

private:
	void showHint(const char *textKey);
	void openPage();

	QStackedWidget *stack_;
	QWidget *hintPage_;
	QLabel *hint_;
	QTimer *waitBrowser_;
	QCef *cef_ = nullptr;
	QPointer<QWidget> browser_; // a QCefWidget
	std::string url_;
};
