# ecad
This filter draws the files that chips and printed circuit boards are made from, as one picture whose longest side is 2048 pixels: the masks of a chip in GDSII or OASIS, all layers together; one layer of a board in Gerber; its holes in Excellon.

| Format | Read | Not read |
|---|---|---|
| GDSII (.gds, .gds.gz) | boundaries, paths, boxes, cells placed once or in rows, turned, mirrored and scaled | texts |
| OASIS (.oas, .oas.gz) | every shape and repetition, compressed blocks | texts, properties |
| Gerber (RS-274X, X2, X3) | apertures, macros, regions, arcs, polarities, steps and repeats, blocks, negatives | the image parameters withdrawn from the format (MI, SF, OF, AS, IR, KO), files that include others |
| Excellon (.drl) | drilled holes, slots, milled lines and arcs, repeated holes | canned circles, swapped or mirrored axes |

A chip is drawn with all of its layers, each in a colour of its own, half
transparent, the largest ones below; the colours are not those of a given
process, which the file does not carry. The top cell with the most in it is
shown. What is smaller than a pixel is blended, by the area it covers.

A layer of a board is drawn alone, as each file holds only one: copper, solder
mask, legend, paste and holes have their own colours, from what the file says
(X2) or from its extension. The picture is that of the film: seen from above,
even for the layers of the bottom.

## Requirements

[CMake](https://cmake.org/) is used as a build system. To install it, follow
[Debian build instructions](developing_in_debian.md).

[Emscripten SDK](https://emscripten.org/) is required for building
WebAssembly artifacts. To install it, follow the
[Download and Install](https://emscripten.org/docs/getting_started/downloads.html)
guide:

```bash
cd $OPT

# Get the emsdk repo.
git clone https://github.com/emscripten-core/emsdk.git

# Enter that directory.
cd emsdk

# Download and install the latest SDK tools.
./emsdk install latest

# Make the "latest" SDK "active" for the current user. (writes ~/.emscripten file)
./emsdk activate latest
```

## Building the accessor

```bash
# Setup EMSDK and other environment variables. In practice EMSDK is set to be
# $OPT/emsdk.
source $OPT/emsdk/emsdk_env.sh

# Assuming you are in the root level of the cloned repo :
emcmake cmake .
emmake make
```

Once built, you can use and distribute ecad_1.wasm with your universal tags.

## Documentation

For more details, please visit our documentation at https://bevara.com/documentation/develop/.
