plugin_dir = join_paths(gs_private_libdir, 'plugins-' + gs_plugin_api_version)
plugin_libs = [
  appstream,
  gio_unix,
  json_glib,
  libsoup,
  libgnomesoftware_dep,
]

subdir('core')
subdir('dpkg')
subdir('dummy')

if get_option('dkms')
  subdir('dkms')
endif
if get_option('flatpak')
  subdir('flatpak')
endif
if get_option('fwupd')
  subdir('fwupd')
endif
if get_option('gudev')
  subdir('modalias')
endif
if get_option('malcontent')
  subdir('malcontent')
endif
if get_option('packagekit')
  subdir('packagekit')
endif
subdir('repos')
if get_option('webapps')
  subdir('epiphany')
endif
if get_option('shell_extensions')
  subdir('shell-extensions')
endif
