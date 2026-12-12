// Dialogs. The executable's dialog resources do not exist natively and the only dialogs the game opens
// are developer tools (the assert dialog and the log-settings dialog, both in LHLog). A dialog is
// therefore a virtual window whose controls appear on first use: DialogBoxParamA runs the dialog procedure's
// WM_INITDIALOG, prints what it put on screen to stderr, and then answers the dialog with Cancel (IDCANCEL).
// For the assert dialog that is "Ignore and continue", the only answer that lets the game run on.
#include "user32_internal.h"

#include <memory>

namespace bw1::user32
{
namespace
{
LRESULT CALLBACK ControlProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Window* control = Find(hwnd);
	if (!control)
		return 0;
	switch (message)
	{
	case BM_SETCHECK:
		control->checkState = (int)wParam;
		return 0;
	case BM_GETCHECK:
		return control->checkState;
	case LB_ADDSTRING:
		control->listItems.push_back(lParam ? (const char*)lParam : "");
		return (LRESULT)control->listItems.size() - 1;
	case LB_RESETCONTENT:
		control->listItems.clear();
		return 0;
	case LB_GETCURSEL:
		return LB_ERR; // nothing is ever selected
	case LB_GETCOUNT:
		return (LRESULT)control->listItems.size();
	case STM_SETIMAGE:
		return 0;
	}
	return DefWindowProcA(hwnd, message, wParam, lParam);
}

LRESULT CALLBACK DialogWindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
	Window* dialog = Find(hwnd);
	if (!dialog)
		return 0;
	if (INT_PTR handled = dialog->dialogProc(hwnd, message, wParam, lParam))
		return handled;
	return DefWindowProcA(hwnd, message, wParam, lParam);
}

Window* DialogOf(HWND hDlg)
{
	Window* dialog = Find(hDlg);
	return dialog && dialog->dialogProc ? dialog : nullptr;
}

Window* Control(HWND hDlg, int id)
{
	Window* dialog = DialogOf(hDlg);
	if (!dialog)
		return nullptr;
	auto it = dialog->controls.find(id);
	if (it != dialog->controls.end())
		return Find(it->second);
	auto control = std::make_unique<Window>();
	control->proc = ControlProc;
	control->parent = hDlg;
	control->id = id;
	control->owner = dialog->owner;
	Window* raw = AddVirtualWindow(std::move(control));
	dialog->controls[id] = ToHandle(raw);
	return raw;
}

void Describe(Window* dialog, LPCSTR templateName)
{
	if (((uintptr_t)templateName >> 16) == 0)
		fprintf(stderr, "bw1: dialog %d opened (no dialog resources natively); its procedure ran WM_INITDIALOG\n",
		        (int)(uintptr_t)templateName);
	else
		fprintf(stderr, "bw1: dialog \"%s\" opened (no dialog resources natively); its procedure ran WM_INITDIALOG\n",
		        templateName);
	if (!dialog->text.empty())
		fprintf(stderr, "bw1:   title: %s\n", dialog->text.c_str());
	for (auto& entry : dialog->controls)
	{
		Window* control = Find(entry.second);
		if (!control)
			continue;
		if (!control->text.empty())
			fprintf(stderr, "bw1:   control %d: %s\n", entry.first, control->text.c_str());
		for (const std::string& item : control->listItems)
			fprintf(stderr, "bw1:   control %d item: %s\n", entry.first, item.c_str());
	}
}
} // namespace
} // namespace bw1::user32

using namespace bw1::user32;

extern "C"
{
INT_PTR WINAPI DialogBoxParamA(HINSTANCE hInstance, LPCSTR lpTemplateName, HWND hWndParent, DLGPROC lpDialogFunc,
                               LPARAM dwInitParam)
{
	(void)hWndParent;
	auto window = std::make_unique<Window>();
	window->proc = DialogWindowProc;
	window->dialogProc = lpDialogFunc;
	window->instance = hInstance;
	window->owner = std::this_thread::get_id();
	HWND hDlg = ToHandle(AddVirtualWindow(std::move(window)));

	lpDialogFunc(hDlg, WM_INITDIALOG, 0, dwInitParam);
	Window* dialog = Find(hDlg);
	Describe(dialog, lpTemplateName);
	if (!dialog->dialogEnded)
		lpDialogFunc(hDlg, WM_COMMAND, MAKEWPARAM(IDCANCEL, 0), 0);
	dialog = Find(hDlg);
	INT_PTR result = dialog->dialogEnded ? dialog->dialogResult : IDCANCEL;
	DestroyWindow(hDlg);
	return result;
}

BOOL WINAPI EndDialog(HWND hDlg, INT_PTR nResult)
{
	Window* dialog = DialogOf(hDlg);
	if (!dialog)
		return FALSE;
	dialog->dialogEnded = true;
	dialog->dialogResult = nResult;
	return TRUE;
}

HWND WINAPI GetDlgItem(HWND hDlg, int nIDDlgItem) { return ToHandle(Control(hDlg, nIDDlgItem)); }

BOOL WINAPI SetDlgItemTextA(HWND hDlg, int nIDDlgItem, LPCSTR lpString)
{
	Window* control = Control(hDlg, nIDDlgItem);
	if (!control)
		return FALSE;
	control->text = lpString ? lpString : "";
	return TRUE;
}

UINT WINAPI GetDlgItemTextA(HWND hDlg, int nIDDlgItem, LPSTR lpString, int cchMax)
{
	Window* control = Control(hDlg, nIDDlgItem);
	if (!control || cchMax <= 0)
		return 0;
	int length = std::min<int>((int)control->text.size(), cchMax - 1);
	memcpy(lpString, control->text.data(), length);
	lpString[length] = 0;
	return length;
}

LRESULT WINAPI SendDlgItemMessageA(HWND hDlg, int nIDDlgItem, UINT Msg, WPARAM wParam, LPARAM lParam)
{
	Window* control = Control(hDlg, nIDDlgItem);
	return control ? SendTo(ToHandle(control), Msg, wParam, lParam) : 0;
}

BOOL WINAPI CheckDlgButton(HWND hDlg, int nIDButton, UINT uCheck)
{
	Window* control = Control(hDlg, nIDButton);
	if (!control)
		return FALSE;
	control->checkState = (int)uCheck;
	return TRUE;
}

UINT WINAPI IsDlgButtonChecked(HWND hDlg, int nIDButton)
{
	Window* control = Control(hDlg, nIDButton);
	return control ? (UINT)control->checkState : 0;
}
} // extern "C"
