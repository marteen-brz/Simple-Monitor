project('simple-monitor', 'c',
  version: '0.1.0',
  meson_version: '>= 1.0',
  default_options: ['c_std=gnu11', 'warning_level=3', 'buildtype=debugoptimized'])

app_id = 'io.github.simplemonitor.SimpleMonitor'
data_dir = get_option('prefix') / get_option('datadir') / 'simple-monitor'

add_project_arguments(
  '-DTM_APP_ID="@0@"'.format(app_id),
  '-DTM_DATA_DIR="@0@"'.format(data_dir),
  '-Wno-overlength-strings',
  language: 'c')

gio = dependency('gio-unix-2.0', version: '>= 2.76')
gtk = dependency('gtk4', version: '>= 4.14')
fontconfig = dependency('fontconfig')

core = static_library('core', 'src/sampler.c', 'src/apps.c', 'src/rows.c', 'src/config.c', dependencies: gio)
resources = import('gnome').compile_resources('tm-resources', 'data/resources.gresource.xml',
  source_dir: 'data', c_name: 'tm')

executable('simple-monitor', 'src/main.c', 'src/window.c', 'src/settings.c', 'src/theme.c', resources,
  link_with: core, dependencies: [gtk, gio, fontconfig], install: true)

install_data('data/fonts/InterVariable.ttf', 'data/fonts/LICENSE.txt', install_dir: data_dir / 'fonts')
install_data('data/io.github.simplemonitor.SimpleMonitor.desktop', install_dir: get_option('datadir') / 'applications')

test('parse', executable('test-parse', 'tests/test-parse.c', include_directories: 'src',
  link_with: core, dependencies: gio))

install_subdir('data/icons/hicolor', install_dir: get_option('datadir') / 'icons',
  exclude_directories: ['scalable/actions'])

# refresh the menu and icon caches; packages do this themselves, and it is fine if a tool is missing
update_icons = find_program('gtk4-update-icon-cache', 'gtk-update-icon-cache', required: false)
if update_icons.found()
  meson.add_install_script(update_icons, '-qtf', get_option('prefix') / get_option('datadir') / 'icons' / 'hicolor',
    skip_if_destdir: true)
endif
update_menu = find_program('update-desktop-database', required: false)
if update_menu.found()
  meson.add_install_script(update_menu, '-q', get_option('prefix') / get_option('datadir') / 'applications',
    skip_if_destdir: true)
endif

# lets "meson devenv -C build ./simple-monitor" find the font before the app is installed
env = environment()
env.set('SIMPLE_MONITOR_DATA', meson.project_source_root() / 'data')
meson.add_devenv(env)
