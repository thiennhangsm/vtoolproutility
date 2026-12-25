Drop the built Rust static library here:
  libminimuxer.a   (aarch64-apple-ios)

Then add the linker flag (see docs/MINIMUXER_SETUP.md):
  OTHER_LDFLAGS = $(inherited) -force_load $(SRCROOT)/Minimuxer/libminimuxer.a
or
  OTHER_LDFLAGS = $(inherited) -L$(SRCROOT)/Minimuxer -lminimuxer

The app compiles and runs without the library; MinimuxerBridge resolves symbols via dlsym.
