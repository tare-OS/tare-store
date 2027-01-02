.PHONY: help deps check test dev dist
.DEFAULT_GOAL := help

# Read here, before any include, so it names this file even when MAKEFILES loads others.
THIS_MAKEFILE := $(lastword $(MAKEFILE_LIST))

# The Check workflow runs make check on every pull request. It does not run
# make test: the store builds against the libraries of Debian testing, which
# the workflow's runner does not have. Run make test on Tare or Debian testing.

BUILD_DIR ?= build
# make dev deletes this directory, so the command line cannot name another.
override PREFIX := $(CURDIR)/install

# What Tare's packaging turns on, and the UI trace that the flow tests need.
SETUP_OPTIONS := -Dui_trace=true -Dapt=true -Dpackagekit_autoremove=true

# The store of install/ finds its own library and plugins by itself. Its
# settings schema it finds through XDG_DATA_DIRS, where install/ has to come
# before the system's: the schema of an installed store lacks the fork's keys.
DEV_ENV := XDG_DATA_DIRS=$(PREFIX)/share:$${XDG_DATA_DIRS:-/usr/local/share:/usr/share}

# The store's version is the one in meson.build. A release is named after its
# branch, dev/vVERSION, so on such a branch make check holds the two together.
VERSION := $(shell sed -n "s/^  version : '\(.*\)',$$/\1/p" meson.build)

# The desktop files are templates, and the validator refuses the build's
# placeholders and the name. It gets copies with both as the build makes them,
# in one directory that each run writes over.
DESKTOP_COPIES := $(or $(TMPDIR),/tmp)/tare-store-check

# The packages the store is built with and those it runs with, as the Debian
# packaging has them, and the tools of the targets below and of the flow tests.
DEPS = $(shell awk '/^(Build-)?Depends:/ {on = 1; next} /^[^ ]/ {on = 0} on' build-aux/debian/control)
DEPS_TOOLS := build-essential, dbus-daemon, desktop-file-utils, git, \
	libglib2.0-bin, mutter, python3, python3-gi, shellcheck, xz-utils

help: ## List the targets
	@awk 'BEGIN {FS = ":.*## "} /^[a-zA-Z_-]+:.*## / {printf " %-6s %s\n", $$1, $$2}' $(THIS_MAKEFILE)

# apt shows what it will install and asks first. For Tare and Debian testing:
# an older Debian has no GTK or libadwaita new enough.
deps: ## Install what building, running and testing the store needs
	sudo apt-get satisfy "$(DEPS) $(DEPS_TOOLS)"

check: ## Lint the scripts, the icons, the metainfo, the catalogue and the desktop files
	@branch=$${GITHUB_HEAD_REF:-$$(git rev-parse --abbrev-ref HEAD)}; \
	case $$branch in dev/v*) \
		if [ "$$branch" != "dev/v$(VERSION)" ]; then \
			echo "meson.build has version '$(VERSION)', and the release branch is $$branch." >&2; \
			exit 1; \
		fi; \
		echo "version $(VERSION) is the release branch's" ;; \
	esac
	git ls-files -z '*.sh' | xargs -0 shellcheck
	@if git grep -l '<radialGradient' -- 'data/icons/*.svg'; then \
		echo "These icons have a radial gradient, which is slow to draw the first time: see src/gnome-software.gresource.xml." >&2; \
		exit 1; \
	fi
	git ls-files -z '*.metainfo.xml.in' | xargs -0 appstreamcli validate --no-net
	git ls-files -z 'data/catalog/*.xml' | xargs -0 appstreamcli validate --no-net
	@set -e; mkdir -p "$(DESKTOP_COPIES)"; \
	for f in $$(git ls-files 'src/*.desktop.in'); do \
		copy="$(DESKTOP_COPIES)/$$(basename "$$f" .in)"; \
		echo "desktop-file-validate $$f"; \
		sed -e 's/@application_id@/org.gnome.Software/' -e 's/@[a-z_]*@//g' "$$f" >"$$copy"; \
		desktop-file-validate "$$copy"; \
	done

$(BUILD_DIR)/build.ninja:
	meson setup $(SETUP_OPTIONS) --prefix $(PREFIX) $(BUILD_DIR)

test: $(BUILD_DIR)/build.ninja ## Build the store and run the unit tests
	meson test -C $(BUILD_DIR)

# The store of this tree, in the session and on the system of whoever runs
# make: it reads their settings, and what it installs or removes is installed
# or removed. It has the application ID of the installed store, and a second
# store with that ID only raises the window of the first, which would show the
# old code. So the one that is running is told to quit, over D-Bus as its
# --quit does, and the new one starts when the ID is free.
#
# install/ is emptied before each install. An install only adds and replaces
# files, and the store loads every plugin in its directory, so a plugin that
# was removed from the tree would stay in the store that is run. The build
# comes first: when it fails, the running store and install/ are as they were.
#
# ARGS goes to the store: make dev ARGS=--verbose.
dev: $(BUILD_DIR)/build.ninja ## Build the store and run it from an emptied install/
	ninja -C $(BUILD_DIR)
	@running () { \
		gdbus call --session --dest org.freedesktop.DBus --object-path /org/freedesktop/DBus \
			--method org.freedesktop.DBus.NameHasOwner org.gnome.Software 2>/dev/null | grep -q true; \
	}; \
	if running; then \
		echo 'Telling the store that is running to quit'; \
		gdbus call --session --dest org.gnome.Software --object-path /org/gnome/Software \
			--method org.gtk.Actions.Activate shutdown '[]' '{}' >/dev/null; \
	fi; \
	n=0; \
	while running; do \
		n=$$((n + 1)); \
		if [ $$n -gt 100 ]; then \
			echo 'The store that was running has not quit.' >&2; \
			exit 1; \
		fi; \
		sleep 0.1; \
	done
	rm -rf -- "$(PREFIX)"
	ninja -C $(BUILD_DIR) install
	$(DEV_ENV) $(PREFIX)/bin/gnome-software $(ARGS)

# The archive is the last commit as git has it, under tare-store-VERSION/:
# what is not committed is not in it. The release attaches it, and Tare's
# packages are built from it.
dist: ## Write the source archive, dist/tare-store-VERSION.tar.xz
	@test -n "$(VERSION)" || { echo 'meson.build names no version.' >&2; exit 1; }
	mkdir -p dist
	git archive --format=tar --prefix=tare-store-$(VERSION)/ -o dist/tare-store-$(VERSION).tar HEAD
	xz -9 -f dist/tare-store-$(VERSION).tar
