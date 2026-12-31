cargs = ['-DG_LOG_DOMAIN="GsPluginPackageKit"']
deps = [
  plugin_libs,
  packagekit,
  gsettings_desktop_schemas,
]

gs_plugin_packagekit = shared_module(
  'gs_plugin_packagekit',
  sources : [
    'gs-plugin-packagekit.c',
    'gs-packagekit-apt-hosts.c',
    'gs-packagekit-helper.c',
    'gs-packagekit-task.c',
    'packagekit-common.c',
  ],
  install : true,
  install_dir: plugin_dir,
  c_args : cargs,
  dependencies : deps,
)

subdir('tests')
