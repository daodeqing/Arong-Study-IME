#ifndef _UNICODE
#define _UNICODE 1
#endif
#ifndef UNICODE
#define UNICODE 1
#endif

#include <Windows.h>
#include <msctf.h>
#include <olectl.h>
#include <oleauto.h>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <vector>

#include "Global/FanyDefines.h"
#include "Key/KeyEventSinkInternal.h"
#include "Candidate/EnumTfCandidates.h"
#include "Compartment/Compartment.h"
#include "IME/MetasequoiaIMEBaseStructure.h"

namespace
{
#define CHECK(cond)                                                                                                    \
    do                                                                                                                 \
    {                                                                                                                  \
        if (!(cond))                                                                                                   \
        {                                                                                                              \
            std::cerr << "Failed at line " << __LINE__ << ": " << #cond << '\n';                                       \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (false)

class MockCandidateString final : public ITfCandidateString
{
  public:
    explicit MockCandidateString(ULONG index, int *liveCount) : _index(index), _liveCount(liveCount)
    {
        if (_liveCount)
        {
            ++(*_liveCount);
        }
    }
    ~MockCandidateString()
    {
        if (_liveCount)
        {
            --(*_liveCount);
        }
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppvObj) override
    {
        if (!ppvObj)
            return E_POINTER;
        *ppvObj = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, __uuidof(ITfCandidateString)))
        {
            *ppvObj = static_cast<ITfCandidateString *>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&_refCount));
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        const LONG cr = InterlockedDecrement(&_refCount);
        if (cr == 0)
        {
            delete this;
        }
        return static_cast<ULONG>(cr);
    }
    STDMETHODIMP GetString(BSTR *pbstr) override
    {
        if (!pbstr)
            return E_INVALIDARG;
        *pbstr = SysAllocString(L"cand");
        return *pbstr ? S_OK : E_OUTOFMEMORY;
    }
    STDMETHODIMP GetIndex(ULONG *pnIndex) override
    {
        if (!pnIndex)
            return E_INVALIDARG;
        *pnIndex = _index;
        return S_OK;
    }

    LONG RefCount() const
    {
        return _refCount;
    }

  private:
    ULONG _index = 0;
    int *_liveCount = nullptr;
    LONG _refCount = 1;
};

class MockCompartment final : public ITfCompartment, public ITfSource
{
  public:
    explicit MockCompartment(VARTYPE vt, LONG i4Val = 0, const wchar_t *bstrVal = nullptr)
        : _vt(vt), _i4Val(i4Val), _bstrVal(bstrVal ? bstrVal : L"")
    {
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppvObj) override
    {
        if (!ppvObj)
            return E_POINTER;
        *ppvObj = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfCompartment))
        {
            *ppvObj = static_cast<ITfCompartment *>(this);
        }
        else if (IsEqualIID(riid, IID_ITfSource))
        {
            *ppvObj = static_cast<ITfSource *>(this);
        }
        else
        {
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&_refCount));
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        const LONG cr = InterlockedDecrement(&_refCount);
        if (cr == 0)
        {
            delete this;
        }
        return static_cast<ULONG>(cr);
    }

    STDMETHODIMP SetValue(TfClientId, const VARIANT *) override
    {
        return S_OK;
    }
    STDMETHODIMP GetValue(VARIANT *pvarValue) override
    {
        if (!pvarValue)
            return E_INVALIDARG;
        // Verify caller initialized VARIANT before GetValue (P2-4).
        if (pvarValue->vt != VT_EMPTY)
        {
            ++uninitializedCalls;
        }
        VariantInit(pvarValue);
        if (_vt == VT_I4)
        {
            pvarValue->vt = VT_I4;
            pvarValue->lVal = _i4Val;
        }
        else if (_vt == VT_BSTR)
        {
            pvarValue->vt = VT_BSTR;
            pvarValue->bstrVal = SysAllocString(_bstrVal.c_str());
        }
        return S_OK;
    }

    STDMETHODIMP AdviseSink(REFIID, IUnknown *punk, DWORD *pdwCookie) override
    {
        if (!punk || !pdwCookie)
            return E_INVALIDARG;
        if (advisedSink)
        {
            advisedSink->Release();
        }
        advisedSink = punk;
        advisedSink->AddRef();
        *pdwCookie = 42;
        return S_OK;
    }
    STDMETHODIMP UnadviseSink(DWORD dwCookie) override
    {
        if (dwCookie != 42 || !advisedSink)
            return CONNECT_E_NOCONNECTION;
        advisedSink->Release();
        advisedSink = nullptr;
        return S_OK;
    }

    int uninitializedCalls = 0;
    IUnknown *advisedSink = nullptr;

  private:
    VARTYPE _vt = VT_EMPTY;
    LONG _i4Val = 0;
    std::wstring _bstrVal;
    LONG _refCount = 1;
};

class MockCompartmentMgr final : public ITfCompartmentMgr
{
  public:
    explicit MockCompartmentMgr(MockCompartment *comp) : _comp(comp)
    {
        if (_comp)
            _comp->AddRef();
    }
    ~MockCompartmentMgr()
    {
        if (_comp)
            _comp->Release();
    }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppvObj) override
    {
        if (!ppvObj)
            return E_POINTER;
        *ppvObj = nullptr;
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_ITfCompartmentMgr))
        {
            *ppvObj = static_cast<ITfCompartmentMgr *>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() override
    {
        return static_cast<ULONG>(InterlockedIncrement(&_refCount));
    }
    STDMETHODIMP_(ULONG) Release() override
    {
        const LONG cr = InterlockedDecrement(&_refCount);
        if (cr == 0)
        {
            delete this;
        }
        return static_cast<ULONG>(cr);
    }

    STDMETHODIMP GetCompartment(REFGUID, ITfCompartment **ppcomp) override
    {
        if (!ppcomp || !_comp)
            return E_FAIL;
        *ppcomp = _comp;
        _comp->AddRef();
        return S_OK;
    }
    STDMETHODIMP ClearCompartment(TfClientId, REFGUID) override
    {
        return S_OK;
    }
    STDMETHODIMP EnumCompartments(IEnumGUID **) override
    {
        return E_NOTIMPL;
    }

  private:
    MockCompartment *_comp = nullptr;
    LONG _refCount = 1;
};

int TestPreeditStyleAtomics()
{
    // P0-3: Lock-free atomic preedit style must survive concurrent readers and
    // writers without data races or invalid values.
    std::atomic<bool> stop{false};
    std::atomic<bool> badRead{false};

    auto writer = [&stop](int id) {
        const wchar_t *styles[3] = {L"raw", L"pinyin", L"empty"};
        for (int i = 0; i < 40000; ++i)
        {
            GlobalSettings::setTsfPreeditStyleFromWide(styles[(i + id) % 3]);
        }
        stop.store(true, std::memory_order_release);
    };
    auto reader = [&stop, &badRead]() {
        while (!stop.load(std::memory_order_acquire))
        {
            const std::string_view sv = GlobalSettings::getTsfPreeditStyle();
            if (sv != GlobalSettings::TsfPreeditStyle::Raw && sv != GlobalSettings::TsfPreeditStyle::Pinyin &&
                sv != GlobalSettings::TsfPreeditStyle::Empty)
            {
                badRead.store(true, std::memory_order_release);
                break;
            }
        }
    };

    std::thread w1(writer, 0);
    std::thread w2(writer, 1);
    std::thread r1(reader);
    std::thread r2(reader);
    w1.join();
    w2.join();
    r1.join();
    r2.join();

    CHECK(!badRead.load());
    GlobalSettings::setTsfPreeditStyleFromWide(nullptr);
    CHECK(GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Raw);
    GlobalSettings::setTsfPreeditStyleFromWide(L"pinyin");
    CHECK(GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Pinyin);
    GlobalSettings::setTsfPreeditStyleFromWide(L"empty");
    CHECK(GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Empty);
    GlobalSettings::setTsfPreeditStyleFromWide(L"unknown");
    CHECK(GlobalSettings::getTsfPreeditStyle() == GlobalSettings::TsfPreeditStyle::Raw);
    return 0;
}

int TestVkPacketMapping()
{
    // P1-11: VK_PACKET lowercase 'a'..'z' must map to 'A'..'Z' in order (not reversed).
    for (WCHAR ch = L'a'; ch <= L'z'; ++ch)
    {
        const UINT expected = static_cast<UINT>(L'A' + (ch - L'a'));
        CHECK(VKeyFromVKPacketAndWchar(VK_PACKET, ch) == expected);
    }
    for (WCHAR ch = L'A'; ch <= L'Z'; ++ch)
    {
        CHECK(VKeyFromVKPacketAndWchar(VK_PACKET, ch) == static_cast<UINT>(ch));
    }
    for (WCHAR ch = L'0'; ch <= L'9'; ++ch)
    {
        CHECK(VKeyFromVKPacketAndWchar(VK_PACKET, ch) == static_cast<UINT>(ch));
    }
    CHECK(VKeyFromVKPacketAndWchar(VK_PACKET, L' ') == VK_SPACE);
    CHECK(VKeyFromVKPacketAndWchar(VK_PACKET, THIRDPARTY_NEXTPAGE) == VK_NEXT);
    CHECK(VKeyFromVKPacketAndWchar(VK_PACKET, THIRDPARTY_PREVPAGE) == VK_PRIOR);
    return 0;
}

int TestEnumTfCandidatesNext()
{
    // P0-6: CEnumTfCandidates::Next(N > 1) must advance ppObj for every element.
    int liveCount = 0;
    auto *c0 = new MockCandidateString(0, &liveCount);
    auto *c1 = new MockCandidateString(1, &liveCount);
    auto *c2 = new MockCandidateString(2, &liveCount);
    CHECK(liveCount == 3);

    CMetasequoiaImeArray<ITfCandidateString *> arr;
    *arr.Append() = c0;
    *arr.Append() = c1;
    *arr.Append() = c2;

    IEnumTfCandidates *pEnum = nullptr;
    CHECK(SUCCEEDED(CEnumTfCandidates::CreateInstance(&pEnum, arr, 0)));
    CHECK(pEnum != nullptr);

    // pcFetched == nullptr with ulCount > 1 must fail with E_INVALIDARG per COM rules.
    ITfCandidateString *badOut[2] = {};
    CHECK(pEnum->Next(2, badOut, nullptr) == E_INVALIDARG);

    ITfCandidateString *out[3] = {nullptr, nullptr, nullptr};
    ULONG fetched = 0;
    CHECK(pEnum->Next(3, out, &fetched) == S_OK);
    CHECK(fetched == 3);
    CHECK(out[0] == c0 && out[1] == c1 && out[2] == c2);
    CHECK(c0->RefCount() == 2 && c1->RefCount() == 2 && c2->RefCount() == 2);

    // Exhausted enum returns S_FALSE and 0 fetched.
    ITfCandidateString *extra = nullptr;
    ULONG extraFetched = 99;
    CHECK(pEnum->Next(1, &extra, &extraFetched) == S_FALSE);
    CHECK(extraFetched == 0);

    for (auto *item : out)
    {
        item->Release();
    }
    pEnum->Release();
    c0->Release();
    c1->Release();
    c2->Release();
    CHECK(liveCount == 0);
    return 0;
}

int TestCompartmentVariantAndSinkRefcount()
{
    // P2-4: CCompartment::_GetCompartmentBOOL/DWORD must VariantInit/VariantClear cleanly.
    {
        auto *comp = new MockCompartment(VT_BSTR, 0, L"non-empty-bstr");
        auto *mgr = new MockCompartmentMgr(comp);
        CCompartment compartment(mgr, 1, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
        BOOL flag = TRUE;
        DWORD dw = 123;
        CHECK(compartment._GetCompartmentBOOL(flag) == S_FALSE);
        CHECK(flag == FALSE);
        CHECK(compartment._GetCompartmentDWORD(dw) == S_FALSE);
        CHECK(dw == 0);
        CHECK(comp->uninitializedCalls == 0);
        mgr->Release();
        comp->Release();
    }
    {
        auto *comp = new MockCompartment(VT_I4, 1);
        auto *mgr = new MockCompartmentMgr(comp);
        CCompartment compartment(mgr, 1, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE);
        BOOL flag = FALSE;
        DWORD dw = 0;
        CHECK(compartment._GetCompartmentBOOL(flag) == S_OK && flag == TRUE);
        CHECK(compartment._GetCompartmentDWORD(dw) == S_OK && dw == 1);
        CHECK(comp->uninitializedCalls == 0);
        mgr->Release();
        comp->Release();
    }

    // P0-6: CCompartmentEventSink held by an external ref must stay alive after
    // owner unadvises + Release() until the external holder releases it.
    {
        auto *comp = new MockCompartment(VT_I4, 1);
        auto *mgr = new MockCompartmentMgr(comp);
        int callbackCount = 0;
        auto callback = [](void *pv, REFGUID) -> HRESULT {
            ++(*static_cast<int *>(pv));
            return S_OK;
        };
        auto *sink = new CCompartmentEventSink(callback, &callbackCount);
        CHECK(SUCCEEDED(sink->_Advise(mgr, GUID_COMPARTMENT_KEYBOARD_OPENCLOSE)));

        // External COM holder takes a ref.
        ITfCompartmentEventSink *externalHolder = nullptr;
        CHECK(SUCCEEDED(sink->QueryInterface(IID_ITfCompartmentEventSink, reinterpret_cast<void **>(&externalHolder))));
        CHECK(externalHolder != nullptr);

        // Owner tears down via _Unadvise() + Release() (never raw delete).
        CHECK(SUCCEEDED(sink->_Unadvise()));
        CHECK(sink->Release() == 1);

        // External holder can still invoke OnChange and Release cleanly without UAF.
        CHECK(SUCCEEDED(externalHolder->OnChange(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE)));
        CHECK(callbackCount == 1);
        CHECK(externalHolder->Release() == 0);

        mgr->Release();
        comp->Release();
    }
    return 0;
}

int TestCStringRangeNonOwningCopy()
{
    // P1-14: CStringRange copy constructor must be a pure non-owning view copy
    // (zero heap allocation per keystroke).
    const WCHAR sample[] = L"nihaoshijie";
    CStringRange original;
    original.Set(sample, 11);
    for (int i = 0; i < 1000; ++i)
    {
        CStringRange copy(original);
        CHECK(copy.Get() == sample);
        CHECK(copy.GetLength() == 11);
    }
    return 0;
}
} // namespace

int main()
{
    if (int rc = TestPreeditStyleAtomics(); rc != 0)
        return rc;
    if (int rc = TestVkPacketMapping(); rc != 0)
        return rc;
    if (int rc = TestEnumTfCandidatesNext(); rc != 0)
        return rc;
    if (int rc = TestCompartmentVariantAndSinkRefcount(); rc != 0)
        return rc;
    if (int rc = TestCStringRangeNonOwningCopy(); rc != 0)
        return rc;

    std::cout << "Windows core hardening regression tests passed\n";
    return 0;
}
