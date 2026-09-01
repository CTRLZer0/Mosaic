# Mosaic compatibility profile for the user-provided MemDBG application.
# Profiles are data, not runtime branches; they can be replaced by a pack.
id=io.github.seregonwar.memdbg
bundle_identifier=io.github.seregonwar.memdbg
executable=MemDBG
version=*
state=experimental
provider=aot
framework=OpenGL
framework=AppKit
notes=OpenGL framebuffer and AppKit input are translated through the iOS compatibility providers.
