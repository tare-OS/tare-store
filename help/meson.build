# SPDX-License-Identifier: GPL-2.0-or-later
# SPDX-FileCopyrightText: 2024 Sid <sidtosh4@gmail.com>

help_files = [
  'index.page',
  'legal.xml',
  'software-licensing.page',
  'software-metadata.page',
]

help_media = [
  'figures/app-context-bar.png',
  'figures/app-screenshot.png',
  'figures/scalable/license-community-built.svg',
  'figures/scalable/license-proprietary-and-special.svg',
  'figures/scalable/license-unknown.svg',
  'figures/scalable/links.svg',
  'figures/scalable/no-links.svg',
  'figures/scalable/symbolic/image-missing-symbolic.svg',
]

# Links to the icons the store itself uses, so that the help shows what the
# app shows. gnome.yelp() can't say how a link is installed: Meson warns about
# each one, and will later install the link itself, which would point nowhere.
# Install them here instead, as copies of the icons.
help_media_links = [
  'C/figures/scalable/symbolic/computer-fail-symbolic.svg',
  'C/figures/scalable/symbolic/contact-symbolic.svg',
  'C/figures/scalable/symbolic/donate-symbolic.svg',
  'C/figures/scalable/symbolic/help-link-symbolic.svg',
  'C/figures/scalable/symbolic/translations-symbolic.svg',
  'C/figures/scalable/symbolic/webpage-symbolic.svg',
]

install_data (help_media_links,
              install_dir: get_option ('datadir') / 'help' / 'C' / meson.project_name () / 'figures' / 'scalable' / 'symbolic',
              install_tag: 'doc',
              follow_symlinks: true,
)

gnome.yelp (meson.project_name (),
            sources: help_files,
            media: help_media,
            symlink_media: true,
)
