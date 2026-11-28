/*
 * bbDialog.cpp
 *
 *  Created on: Feb 25, 2013
 *      Author: ULUMU
 */

#include "bbDialog.h"
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <errno.h>
#include "../logging.h"

#define CHECK(x)                    \
	if (BPS_SUCCESS != x)           \
	{	                            \
		SLOG("Failed calling [%s], err:%d", #x, errno); \
		return;                     \
	}

#define CHECKR(x)                      \
	if (BPS_SUCCESS != x)              \
	{	                               \
		SLOG("Failed calling [%s], err:%d", #x, errno); \
		return -1;                     \
	}

bbDialog::bbDialog() {
	mDialog = 0;
	CHECK( dialog_request_events(0) );
}

bbDialog::~bbDialog() {
	if (mDialog) dialog_destroy(mDialog);
	mDialog = 0;
}


void bbDialog::showAlert(const char *title, const char *content)
{
    const char* okay_button_context = "Okay";

    if (title || content)
    {
    	CHECK( dialog_create_alert(&mDialog) );

		if (mDialog)
		{
			if (title)   CHECK( dialog_set_title_text(mDialog, title) );
			if (content) CHECK( dialog_set_alert_message_text(mDialog, content) );
			CHECK( dialog_add_button(mDialog, DIALOG_OK_LABEL, true, okay_button_context, true) );

			CHECK( dialog_show(mDialog) );

			while (1) {
				bps_event_t *event = 0;

				bps_get_event(&event, -1);    // -1 means that the function waits
											  // for an event before returning

				if (event)
				{
					if (bps_event_get_domain(event) == dialog_get_domain())
					{
						CHECK( dialog_event_get_selected_index(event) );
						CHECK( dialog_event_get_selected_label(event) );
						CHECK( dialog_event_get_selected_context(event) );
						break;
					}
				}
			}
		}
    }
}


int bbDialog::showPopuplistDialog(const char **list, int listCount, const char *title)
{
	/* GBA10: on the Q20 (10.3) dialog_event_get_popuplist_selected_indices() failed (log: err 260)
	   and the selection was lost. Now: the first item is preselected, only DIALOG_RESPONSE
	   events are handled, and if the indices cannot be read the preselected item is used.
	   Returns the index, -2 when cancelled, -1 on error. */
	const char*  cancel_button_context = "Canceled";
	const char*  okay_button_context   = "Okay";
	const char*  label;
	int          index = -1;
	int          presel[1] = { 0 };

	if (list && (listCount > 0) )
	{
		CHECKR( dialog_create_popuplist(&mDialog) );
		CHECKR( dialog_set_popuplist_items(mDialog, list, listCount) );
		if (title) CHECKR( dialog_set_title_text(mDialog, title) );

		CHECKR( dialog_add_button(mDialog, DIALOG_CANCEL_LABEL, true, cancel_button_context, true) );
		CHECKR( dialog_add_button(mDialog, DIALOG_OK_LABEL,     true, okay_button_context,   true) );

		CHECKR( dialog_set_popuplist_multiselect(mDialog, false) );
		if (dialog_set_popuplist_selected_indices(mDialog, presel, 1) != BPS_SUCCESS)
			SLOG("popuplist: preselect failed");

		CHECKR( dialog_show(mDialog) );

		while(1)
		{
			bps_event_t *event = 0;

			bps_get_event(&event, -1);

			if (event && bps_event_get_domain(event) == dialog_get_domain())
			{
				int code = bps_event_get_code(event);
				if (code != DIALOG_RESPONSE)
				{
					SLOG("popuplist: dialog event code %d ignored", code);
					continue;
				}

				label = dialog_event_get_selected_label(event);
				int button = dialog_event_get_selected_index(event);
				const char *ctx = (const char *)dialog_event_get_selected_context(event);
				SLOG("popuplist: response label='%s' button=%d ctx='%s'", label ? label : "(null)", button, ctx ? ctx : "(null)");

				bool ok = (label && strcmp(label, DIALOG_OK_LABEL) == 0) || (ctx && strcmp(ctx, okay_button_context) == 0);
				bool cancel = (label && strcmp(label, DIALOG_CANCEL_LABEL) == 0) || (ctx && strcmp(ctx, cancel_button_context) == 0);

				if (ok || !cancel)
				{
					int *indices = 0;
					int num = 0;
					if (dialog_event_get_popuplist_selected_indices(event, &indices, &num) == BPS_SUCCESS && num > 0 && indices)
					{
						index = indices[0];
						SLOG("popuplist: selected index %d", index);
					}
					else
					{
						index = presel[0];
						SLOG("popuplist: indices unavailable (errno %d), using preselected %d", errno, index);
					}
					if (indices) bps_free(indices);
				}
				else
				{
					index = -2;
				}

				break;
			}
		}
	}

	return index;
}

void bbDialog::showNotification(const char *content)
{
	if (content)
	{
		CHECK( dialog_create_toast(&mDialog) );

		if (content) CHECK( dialog_set_toast_message_text(mDialog, content) );

		CHECK( dialog_set_toast_position(mDialog, DIALOG_POSITION_TOP_CENTER) );

		CHECK( dialog_show(mDialog) );

		while(1)
		{
			bps_event_t *event = 0;

			bps_get_event(&event, -1);

			if (event)
			{
				if (bps_event_get_domain(event) == dialog_get_domain())
				{
					break;
				}
			}
		}
	}
}



