/* SPDX-License-Identifier: AGPL-3.0-only
 * ABI: macOS SDK VideoToolbox/VTProfessionalVideoWorkflow.h, void(void).
 * These calls opt in to desktop professional codecs/Media Extensions. iOS
 * provides its own codecs through the native re-export and has no such
 * desktop extensions to register. Codec availability queries remain native.
 */
__attribute__((visibility("default")))
void VTRegisterProfessionalVideoWorkflowVideoDecoders(void) {}

__attribute__((visibility("default")))
void VTRegisterProfessionalVideoWorkflowVideoEncoders(void) {}
