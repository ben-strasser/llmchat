// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LLM_PENPAL_COPYMENU_H
#define LLM_PENPAL_COPYMENU_H

class QLabel;

// Makes the text of a label selectable and gives it a context menu to copy it.
// QLabel does not reliably show one of its own.
void makeCopyable(QLabel *label);

#endif // LLM_PENPAL_COPYMENU_H
