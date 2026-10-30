#pragma once
#include "Common.h"

class CClassFactory : public IClassFactory {
private:
    LONG m_cRef;
    CLSID m_clsid;

public:
    CClassFactory(REFCLSID rclsid);
    virtual ~CClassFactory();

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID riid, void **ppv);
    IFACEMETHODIMP_(ULONG) AddRef();
    IFACEMETHODIMP_(ULONG) Release();

    // IClassFactory
    IFACEMETHODIMP CreateInstance(IUnknown *pUnkOuter, REFIID riid, void **ppv);
    IFACEMETHODIMP LockServer(BOOL fLock);
};
