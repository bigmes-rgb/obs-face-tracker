Follower model for the "Whole person" detector: follows the presenter on every frame between detector looks, so the
camera knows where they are now instead of a quarter to half a second ago.

nanotrack_backbone.*, nanotrack_head.*  NanoTrack V2 (MobileNetV3 backbone, 255 x 255 search area)

NanoTrack is by HonglinChu, published under the Apache License 2.0 (https://www.apache.org/licenses/LICENSE-2.0).
Source: https://github.com/HonglinChu/SiamTrackers (NanoTrack/models/nanotrackv2), converted from ONNX to ncnn with
pnnx; the inputs and outputs were renamed to input/output (backbone) and input1, input2, output1, output2 (head).
