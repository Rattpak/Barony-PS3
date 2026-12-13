#pragma once

namespace barony::render {

// The game can request one extra pass between the UI and the display.
// Initialize it before restoring the previous framebuffer, since init()
// changes the current framebuffer and texture bindings.
template<class Target>
Target* prepareGuiTarget(Target& small,Target& large,int width,int height,
                         bool downscale,bool upscale,int minFilter,int magFilter)
{
    // The RSX target size fields accept dimensions up to 4095. An invalid
    // optional scale goes through the ordinary single-pass GUI instead.
    const bool down=downscale && width>=2 && height>=2 && width<8192 && height<8192;
    const bool up=!downscale && upscale && width>0 && height>0 &&
                  width<=4095/3 && height<=4095/3;
    if(!down && small.fbo) small.destroy();
    if(!up && large.fbo) large.destroy();
    if(!down && !up) return nullptr;
    auto& target=down ? small : large;
    // framebuffer::init reuses an existing allocation of the same size.
    target.init(down ? width/2 : width*3,down ? height/2 : height*3,minFilter,magFilter);
    return &target;
}

} // namespace barony::render
