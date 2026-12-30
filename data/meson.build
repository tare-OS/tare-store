subdir('catalog')
subdir('metainfo')
subdir('icons')

compiled_schemas = gnome.compile_schemas(
  depend_files: 'org.gnome.software.gschema.xml')
install_data('org.gnome.software.gschema.xml',
             install_dir : join_paths(get_option('datadir'), 'glib-2.0', 'schemas'))

install_data('bash-completion/gnome-software',
             install_dir : join_paths(get_option('datadir'), 'bash-completion', 'completions'))
