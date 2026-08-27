#import <Foundation/Foundation.h>

//
// Shim AudioUnit per iOS: macOS espone AudioUnit.framework come framework
// separato, ma su iOS (in particolare iOS 26) il path
// /System/Library/Frameworks/AudioUnit.framework/AudioUnit non è più nel
// dyld cache: l'intera API AudioUnit (AudioComponent, AUAudioUnit, tipi
// CoreAudio) vive in AudioToolbox.framework.
//
// Guest macOS come Chromium/Brave linkano forte
// /System/Library/Frameworks/AudioUnit.framework/AudioUnit; l'host riscrive
// il load command su @rpath/MH.framework/MH (identità dyld DISTINTA, stesso
// pattern di MI/IOKit) e questo shim re-esporta AudioToolbox, così tutti i
// simboli AudioUnit risolvono sul framework iOS nativo.
//

// Simbolo di ancoraggio: garantisce che il framework non sia vuoto e dà un
// punto di riferimento al linker.
__attribute__((visibility("default")))
const void* MosaicAudioShimVersion(void) {
    return (const void*)0x1;
}