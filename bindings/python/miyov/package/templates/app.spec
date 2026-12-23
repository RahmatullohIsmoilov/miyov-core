# The files are finished: nothing is compiled, stripped or searched.
%global debug_package %{nil}
%global __os_install_post %{nil}
%global _build_id_links none

Name: @PACKAGE@
Version: @VERSION@
Release: 1
Summary: @SUMMARY@
License: @LICENSE@
Vendor: @PUBLISHER@
Packager: @PUBLISHER@ <@CONTACT@>
@HOMEPAGE_LINE@AutoReqProv: no
Requires: @RUNTIME@
Requires: libfontconfig.so.1()(64bit)
Requires: libwayland-client.so.0()(64bit)
Requires: libX11.so.6()(64bit)
Requires: libxkbcommon.so.0()(64bit)
Recommends: libvulkan.so.1()(64bit)
Recommends: google-noto-color-emoji-fonts

%description
@SUMMARY@.

%install
mkdir -p "%{buildroot}"
cp -a "@TREE@/usr" "%{buildroot}/usr"

%files
%defattr(-,root,root,-)
/usr/bin/@PACKAGE@
/usr/lib/@PACKAGE@
/usr/share/applications/@ID@.desktop
/usr/share/icons/hicolor/*/apps/@ID@.png
/usr/share/metainfo/@ID@.metainfo.xml
%doc /usr/share/doc/@PACKAGE@
