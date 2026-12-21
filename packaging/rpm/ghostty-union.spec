%global __provides_exclude_from ^%{_libdir}/ghostty-union/.*$
%global __requires_exclude ^libghostty-vt\.so\.1
%global debug_package %{nil}

Name:           ghostty-union
Version:        %{pkg_version}
Release:        1%{?dist}
Summary:        Native Qt6 terminal emulator powered by libghostty-vt
License:        MIT
URL:            https://github.com/AndrewK4758/ghostty-union
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  cmake >= 3.24
BuildRequires:  gcc-c++
BuildRequires:  ninja-build
BuildRequires:  qt6-qtbase-devel >= 6.8
BuildRequires:  libGL-devel
BuildRequires:  libxkbcommon-devel
BuildRequires:  dbus-devel

Recommends:     qt6-qtwayland
Recommends:     NetworkManager

%description
Ghostty Union is a native Qt6 Widgets terminal emulator powered by
libghostty-vt, featuring Solar Forge styling, dynamic nested split panes,
session restoration, and a live system telemetry cockpit bar.

%prep
%autosetup -n %{name}-%{version}

%build
# Invoke raw cmake rather than %%cmake so Fedora's macro cannot force
# -DCMAKE_SKIP_RPATH=ON and strip the $ORIGIN private library RPATH.
cmake -S . -B build \
    -GNinja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=%{_prefix} \
    -DCMAKE_PREFIX_PATH=%{ghostty_vt_prefix} \
    -DCMAKE_SKIP_RPATH=OFF \
    -DCMAKE_INSTALL_RPATH_USE_LINK_PATH=OFF \
    -DGHOSTTY_UNION_ENABLE_KSYSGUARD=OFF \
    -DGHOSTTY_UNION_PACKAGED=ON \
    -DGHOSTTY_UNION_PACKAGE_MANAGER=rpm \
    -DGHOSTTY_UNION_PRIVATE_LIBDIR=%{_lib}/ghostty-union
cmake --build build -j"$(nproc)"

%check
%if !0%{?skip_tests}
LD_LIBRARY_PATH="%{ghostty_vt_prefix}/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    QT_QPA_PLATFORM=offscreen \
    ctest --test-dir build --output-on-failure
%endif

%install
DESTDIR=%{buildroot} cmake --install build
install -d %{buildroot}%{_libdir}/ghostty-union
cp -a %{ghostty_vt_prefix}/lib/libghostty-vt.so.1* %{buildroot}%{_libdir}/ghostty-union/

%files
%if 0%{?has_license_file}
%license LICENSE
%endif
%{_bindir}/ghostty-union
%dir %{_libdir}/ghostty-union
%{_libdir}/ghostty-union/libghostty-vt.so.1*
%{_datadir}/applications/ghostty-union.desktop
%{_datadir}/icons/hicolor/scalable/apps/ghostty-union.svg

%changelog
* Mon Dec 21 2026 Andrew Klapper <ak475826@gmail.com> - %{pkg_version}-1
- Initial packaged RPM release with private RPATH libghostty-vt
