Name:       patch-sailfishconnect-clipboard
Summary:    Home screen patch: send copied text through Sailfish Connect
Version:    0.1.0
Release:    1
License:    GPLv3
BuildArch:  noarch
Requires:   patchmanager

%description
Patchmanager patch for the home screen. Each time the clipboard changes, the
text is handed over to Sailfish Connect, which sends it to the paired devices
when the setting "Send copied text automatically" is switched on.

%install
mkdir -p %{buildroot}/usr/share/patchmanager/patches/sailfishconnect-clipboard
cp %{_sourcedir}/sailfishconnect-clipboard/patch.json %{_sourcedir}/sailfishconnect-clipboard/unified_diff.patch %{buildroot}/usr/share/patchmanager/patches/sailfishconnect-clipboard/

%files
/usr/share/patchmanager/patches/sailfishconnect-clipboard
