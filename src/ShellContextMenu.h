#pragma once
// ShellContextMenu.h  –  Explorer context menu handler
// "Play with StarPlayer" (replace playlist) / "Enqueue in StarPlayer" (append
// to the running instance). Multi-select: all selected media files are passed
// on the command line; Enqueue targets the running window via WM_COPYDATA.
#include <windows.h>
#include <shlobj.h>
#include <string>
#include <vector>

class CStarPlayerContextMenu : public IShellExtInit, public IContextMenu {
public:
    CStarPlayerContextMenu() : m_cRef(1) {}

    // IUnknown
    STDMETHODIMP QueryInterface(REFIID riid, void** ppv) override;
    STDMETHODIMP_(ULONG) AddRef() override;
    STDMETHODIMP_(ULONG) Release() override;

    // IShellExtInit
    STDMETHODIMP Initialize(PCIDLIST_ABSOLUTE pidlFolder, IDataObject* pdtobj, HKEY hkeyProgID) override;

    // IContextMenu
    STDMETHODIMP QueryContextMenu(HMENU hmenu, UINT indexMenu, UINT idCmdFirst,
                                  UINT idCmdLast, UINT uFlags) override;
    STDMETHODIMP InvokeCommand(LPCMINVOKECOMMANDINFO pici) override;
    STDMETHODIMP GetCommandString(UINT_PTR idCmd, UINT uType, UINT* pwReserved,
                                  CHAR* pszName, UINT cchMax) override;

private:
    LONG m_cRef;
    std::vector<std::wstring> m_files;

    static bool IsMediaFile(const std::wstring& path);
    bool Launch(const std::wstring& args);
};
