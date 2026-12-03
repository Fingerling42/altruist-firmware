#include "pages.h"
#include "../../intl.h"
#include "../html-content.h"
#include "../utils.h"

void webserver_provision_page(String& page_content) {
	append_app_page_body_start(page_content, FPSTR(INTL_PROVISION_INTRO));

	page_content += F("<section class='hub-backup__panel hub-provision'>"
		"<h3 class='hub-backup__title'>");
	page_content += FPSTR(INTL_PROVISION_CURRENT);
	page_content += F("</h3><p class='code-mono hub-provision__addr' id='provision-current'>—</p>"
		"</section>"
		"<form id='provision-form' class='page-form hub-provision' autocomplete='off' onsubmit='return false;'"
		" data-err-hex='");
	page_content += FPSTR(INTL_PROVISION_ERR_HEX);
	page_content += F("' data-err-install='");
	page_content += FPSTR(INTL_PROVISION_ERR_INSTALL);
	page_content += F("' data-confirm-install='");
	page_content += FPSTR(INTL_PROVISION_CONFIRM);
	page_content += F("' data-ok-install='");
	page_content += FPSTR(INTL_PROVISION_OK);
	page_content += F("'>"
		"<div id='provision-status' class='ui-notice' hidden></div>"
		"<section class='config-section'><h2 class='config-section__title'>");
	page_content += FPSTR(INTL_PROVISION_HEX);
	page_content += F("</h2><div class='config-section__body'>"
		"<textarea id='provision-hex' rows='2' spellcheck='false' autocapitalize='off' autocomplete='off'></textarea>"
		"<p class='form-hint'>");
	page_content += FPSTR(INTL_PROVISION_HEX_HINT);
	page_content += F("</p>"
		"<label class='guest-option' for='provision-ack'>"
		"<input type='checkbox' id='provision-ack'>"
		"<span>");
	page_content += FPSTR(INTL_PROVISION_ACK);
	page_content += F("</span></label>"
		"<div class='confirm-action__buttons' style='margin-top:12px'>"
		"<button type='button' class='confirm-btn confirm-btn--danger' id='provision-install' disabled>");
	page_content += FPSTR(INTL_PROVISION_INSTALL);
	page_content += F("</button></div></div></section></form>"
		"<script src='" WEB_STATIC_PROVISION_JS_HREF "' defer></script>");

	append_app_page_body_end(page_content);
}
