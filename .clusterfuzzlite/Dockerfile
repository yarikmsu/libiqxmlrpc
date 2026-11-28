# ClusterFuzzLite build image for libiqxmlrpc.
# https://google.github.io/clusterfuzzlite/build-integration/
#
# ClusterFuzzLite builds this from the repository root, so the checkout being
# tested is copied in below instead of being cloned.

FROM gcr.io/oss-fuzz-base/base-builder

# Boost is only used header-only (lockfree). OpenSSL is linked statically.
RUN apt-get update && apt-get install -y --no-install-recommends \
        libboost-dev \
        libssl-dev \
    && rm -rf /var/lib/apt/lists/*

# libxml2 is built from source by build.sh, so it carries the same sanitizer
# instrumentation and can be linked statically (the runner image has no
# libxml2). Pinned to the v2.15.4 commit so fuzzing results don't change under
# us; the build fails if the tag is ever moved. Cloned from GNOME's GitHub
# mirror, which the GitHub-hosted runners reach more reliably than
# gitlab.gnome.org. To update: change both values, taking the commit from
# git ls-remote https://github.com/GNOME/libxml2.git 'refs/tags/<tag>^{}'
ARG LIBXML2_TAG=v2.15.4
ARG LIBXML2_COMMIT=96498992efa48d52b0e8b83058bd88dbdaf153c1
RUN git clone --depth 1 --branch "$LIBXML2_TAG" \
        https://github.com/GNOME/libxml2.git $SRC/libxml2 \
    && actual="$(git -C $SRC/libxml2 rev-parse HEAD)" \
    && if [ "$actual" != "$LIBXML2_COMMIT" ]; then \
           echo "libxml2 $LIBXML2_TAG is commit $actual, expected $LIBXML2_COMMIT" >&2; \
           exit 1; \
       fi

COPY . $SRC/libiqxmlrpc
WORKDIR $SRC/libiqxmlrpc
COPY .clusterfuzzlite/build.sh $SRC/
