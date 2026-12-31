// Packaged desktop companion. Only Windows App Installer handles network and deployment.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Management.Deployment.h>
#include "HaemoFeed.h" // generated alongside the preview descriptor

using namespace winrt::Windows::ApplicationModel;
using namespace winrt::Windows::Management::Deployment;

namespace {
constexpr bool matches(std::wstring_view name, std::wstring_view publisher, std::wstring_view uri) {
    return name == L"HumanDotPy.HaemoRemote.Preview" && publisher == L"CN=HumanDotPy" &&
           uri == previewFeed;
}

constexpr bool canUpdate(PackageUpdateAvailability state) {
    return state == PackageUpdateAvailability::Available || state == PackageUpdateAvailability::Required;
}

static_assert(matches(L"HumanDotPy.HaemoRemote.Preview", L"CN=HumanDotPy", previewFeed));
static_assert(!matches(L"HumanDotPy.HaemoRemote", L"CN=HumanDotPy", previewFeed));
static_assert(!matches(L"HumanDotPy.HaemoRemote.Preview", L"CN=Other", previewFeed));
static_assert(!matches(L"HumanDotPy.HaemoRemote.Preview", L"CN=HumanDotPy", L"file:///update"));
static_assert(!canUpdate(PackageUpdateAvailability::Unknown));
static_assert(!canUpdate(PackageUpdateAvailability::Error));
static_assert(!canUpdate(PackageUpdateAvailability::NoUpdates));

int report(const wchar_t *text, bool error = false) {
    MessageBoxW(nullptr, text, L"Haemo Remote Preview", MB_OK | (error ? MB_ICONWARNING : MB_ICONINFORMATION));
    return error ? 1 : 0;
}

int windowsError(winrt::hresult code) {
    wchar_t message[256];
    swprintf_s(message, L"Windows could not complete the update (0x%08X).\n"
        L"Check your connection and try again. If Haemo is in use, close it and open the original App Installer file.",
        static_cast<unsigned>(code.value));
    return report(message, true);
}
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) try {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    // Calling CheckUpdateAvailabilityAsync directly on Package::Current can return E_ACCESSDENIED.
    const PackageManager manager;
    const auto package = manager.FindPackageForUser(L"", Package::Current().Id().FullName());
    if (!package) return report(L"Haemo Remote Preview is not registered for this user.", true);
    const auto source = package.GetAppInstallerInfo();
    if (!source || !source.Uri() ||
        !matches(package.Id().Name(), package.Id().Publisher(), source.Uri().AbsoluteUri())) {
        return report(L"Update source mismatch. Install this preview through its original App Installer file.", true);
    }

    const auto check = package.CheckUpdateAvailabilityAsync().get();
    if (check.ExtendedError().value < 0) return windowsError(check.ExtendedError());
    if (check.Availability() == PackageUpdateAvailability::NoUpdates) {
        const auto version = package.Id().Version();
        wchar_t message[128];
        swprintf_s(message, L"Haemo Remote Preview %hu.%hu.%hu.%hu is up to date.",
            version.Major, version.Minor, version.Build, version.Revision);
        return report(message);
    }
    if (!canUpdate(check.Availability()))
        return report(L"Windows could not verify update availability. Try again later.", true);

    // Keep Windows confirmation and reputation checks. Never force another process to exit.
    const auto result = manager.RequestAddPackageByAppInstallerFileAsync(
        source.Uri(), AddPackageByAppInstallerOptions::LimitToExistingPackages, nullptr).get();
    if (result.ExtendedErrorCode().value < 0) return windowsError(result.ExtendedErrorCode());
    return report(L"Windows accepted the update. Close Haemo and reopen it from Start.");
} catch (const winrt::hresult_error &error) {
    return windowsError(error.code());
} catch (...) {
    return report(L"Could not check for updates.", true);
}
