# SPDX-License-Identifier: GPL-2.0-or-later

packagekit_tests = {
  'packagekit': {
    'source': [
      'packagekit.c',
      '../gs-packagekit-apt-hosts.c',
      '../gs-packagekit-helper.c',
      '../packagekit-common.c',
    ],
  },
  'packagekit-install-job': {
    'source': [
      'install-job.c',
      '../gs-packagekit-apt-hosts.c',
      '../gs-packagekit-helper.c',
      '../gs-packagekit-task.c',
      '../gs-plugin-packagekit.c',
      '../packagekit-common.c',
    ],
  },
}

test_env = environment()
test_env.set('G_TEST_SRCDIR', meson.current_source_dir())
test_env.set('G_TEST_BUILDDIR', meson.current_build_dir())

foreach test_name, extra_args : packagekit_tests
  source = extra_args.get('source', test_name + '.c')

  if installed_tests_enabled
    test_conf = configuration_data()
    test_conf.set('installed_tests_dir', installed_tests_execdir)
    test_conf.set('program', test_name)
    configure_file(
      input: installed_tests_template,
      output: test_name + '.test',
      install_dir: installed_tests_metadir,
      install_tag: 'tests',
      configuration: test_conf,
    )
  endif

  exe = executable(test_name, source,
    include_directories: include_directories('..'),
    c_args: cargs,
    dependencies: deps,
    install_dir: installed_tests_execdir,
    install_tag: 'tests',
    install: installed_tests_enabled,
    install_rpath: gs_private_libdir,
  )

  test(test_name, exe,
    protocol: 'tap',
    env: test_env,
    timeout: 30,
    depends: [compiled_schemas],
    suite: ['plugins', 'packagekit'],
  )
endforeach
