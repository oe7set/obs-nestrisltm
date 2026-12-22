// SPDX-License-Identifier: GPL-2.0-or-later
#include "ltm-dock.hpp"
#include "ltm-client.hpp"

#include <browser-panel.hpp>
#include <obs-module.h>
#include <plugin-support.h>

#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QVBoxLayout>

LtmDock::LtmDock(QWidget *parent) : QWidget(parent)
{
	setMinimumSize(280, 200);
	stack_ = new QStackedWidget(this);
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(stack_);

	hintPage_ = new QWidget(stack_);
	auto *box = new QVBoxLayout(hintPage_);
	hint_ = new QLabel(hintPage_);
	hint_->setWordWrap(true);
	hint_->setAlignment(Qt::AlignCenter);
	auto *retry = new QPushButton(QString::fromUtf8(obs_module_text("Dock.Retry")), hintPage_);
	box->addStretch();
	box->addWidget(hint_);
	box->addWidget(retry, 0, Qt::AlignHCenter);
	box->addStretch();
	stack_->addWidget(hintPage_);
	connect(retry, &QPushButton::clicked, this, [] { LtmClient::instance().retryNow(); });

	// The browser module starts in the background.
	waitBrowser_ = new QTimer(this);
	waitBrowser_->setInterval(200);
	connect(waitBrowser_, &QTimer::timeout, this, &LtmDock::openPage);

	showHint("Dock.Offline");
}

void LtmDock::showHint(const char *textKey)
{
	hint_->setText(QString::fromUtf8(obs_module_text(textKey)));
	stack_->setCurrentWidget(hintPage_);
}

void LtmDock::statusChanged()
{
	switch (LtmClient::instance().status()) {
	case LtmStatus::Connected:
		// A fresh login for this connection; the page follows in openTicket().
		LtmClient::instance().send("{\"type\":\"ticket\"}");
		break;
	case LtmStatus::Incompatible:
		showHint("Dock.Incompatible");
		break;
	case LtmStatus::Refused:
		showHint("Dock.Refused");
		break;
	case LtmStatus::Offline:
		showHint("Dock.Offline");
		break;
	}
}

void LtmDock::openTicket(const std::string &ticket)
{
	url_ = LtmClient::instance().baseUrl() + "/obs/dock?ticket=" + ticket;
	if (!cef_) {
		cef_ = obs_browser_init_panel();
		if (!cef_) {
			obs_log(LOG_WARNING, "obs-browser is missing: the dock cannot show its page");
			showHint("Dock.NoBrowser");
			return;
		}
		cef_->init_browser();
	}
	openPage();
}

void LtmDock::openPage()
{
	if (!cef_)
		return;
	if (!cef_->initialized()) {
		waitBrowser_->start();
		return;
	}
	waitBrowser_->stop();
	if (url_.empty())
		return;
	if (browser_) {
		static_cast<QCefWidget *>(browser_.data())->setURL(url_);
	} else {
		browser_ = cef_->create_widget(stack_, url_);
		if (!browser_) {
			showHint("Dock.NoBrowser");
			return;
		}
		stack_->addWidget(browser_);
	}
	url_.clear(); // a ticket works once
	stack_->setCurrentWidget(browser_);
}

void LtmDock::shutdown()
{
	waitBrowser_->stop();
	if (browser_) {
		static_cast<QCefWidget *>(browser_.data())->closeBrowser();
		delete browser_.data();
	}
	delete cef_;
	cef_ = nullptr;
}
