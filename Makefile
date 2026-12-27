.PHONY: help check test dist
.DEFAULT_GOAL := help

# Read here, before any include, so it names this file even when MAKEFILES loads others.
THIS_MAKEFILE := $(lastword $(MAKEFILE_LIST))

# The Check workflow runs make check on every pull request. It does not run
# make test: the store builds against the libraries of Debian testing, which
# the workflow's runner does not have. Run make test on Tare or Debian testing.

BUILD_DIR ?= build

# The store's version is the one in meson.build. A release is named after its
# branch, dev/vVERSION, so on such a branch make check holds the two together.
VERSION := $(shell sed -n "s/^  version : '\(.*\)',$$/\1/p" meson.build)

# The desktop files are templates, and the validator refuses the build's
# placeholders and the name. It gets copies with both as the build makes them,
# in one directory that each run writes over.
DESKTOP_COPIES := $(or $(TMPDIR),/tmp)/tare-store-check

help: ## List the targets
	@awk 'BEGIN {FS = ":.*## "} /^[a-zA-Z_-]+:.*## / {printf " %-6s %s\n", $$1, $$2}' $(THIS_MAKEFILE)

check: ## Lint the scripts, the metainfo and the desktop files
	@branch=$${GITHUB_HEAD_REF:-$$(git rev-parse --abbrev-ref HEAD)}; \
	case $$branch in dev/v*) \
		if [ "$$branch" != "dev/v$(VERSION)" ]; then \
			echo "meson.build has version '$(VERSION)', and the release branch is $$branch." >&2; \
			exit 1; \
		fi; \
		echo "version $(VERSION) is the release branch's" ;; \
	esac
	git ls-files -z '*.sh' | xargs -0 shellcheck
	git ls-files -z '*.metainfo.xml.in' | xargs -0 appstreamcli validate --no-net
	@set -e; mkdir -p "$(DESKTOP_COPIES)"; \
	for f in $$(git ls-files 'src/*.desktop.in'); do \
		copy="$(DESKTOP_COPIES)/$$(basename "$$f" .in)"; \
		echo "desktop-file-validate $$f"; \
		sed -e 's/@application_id@/org.gnome.Software/' -e 's/@[a-z_]*@//g' "$$f" >"$$copy"; \
		desktop-file-validate "$$copy"; \
	done

test: ## Build the store and run the unit tests
	test -d $(BUILD_DIR) || meson setup -Dui_trace=true --prefix $(CURDIR)/install $(BUILD_DIR)
	meson test -C $(BUILD_DIR)

# The archive is the last commit as git has it, under tare-store-VERSION/:
# what is not committed is not in it. The release attaches it, and Tare's
# packages are built from it.
dist: ## Write the source archive, dist/tare-store-VERSION.tar.xz
	@test -n "$(VERSION)" || { echo 'meson.build names no version.' >&2; exit 1; }
	mkdir -p dist
	git archive --format=tar --prefix=tare-store-$(VERSION)/ -o dist/tare-store-$(VERSION).tar HEAD
	xz -9 -f dist/tare-store-$(VERSION).tar
