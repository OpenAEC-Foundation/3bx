# Shader stage interfaces

Vertex attributes and vertex-to-fragment values use explicit locations and types.
A fragment shader may consume any subset of the vertex shader's outputs; declaration
order and unused outputs do not change the remaining locations.

```dynlex
import lib/shader.dl

if this is a vertex shader:
    set position to the vertex input named "position" at location 0 of type an aggregate of 4 floating-point number values
    set material to the vertex input named "material" at location 1 of type an unsigned 32 bit integer
    set the flat shader interpolant named "material" at location 3 to material
    unpack position into clipX, clipY, clipZ and clipW
    set the output position with x clipX, y clipY, z clipZ and w clipW

if this is a fragment shader:
    set material to the flat shader interpolant named "material" at location 3 of type an unsigned 32 bit integer
    set shade to 0.25
    if material = 1 and the fragment is front facing:
        set shade to 0.75
    set the fragment color to shade, shade and shade
```

## Working with several components

`unpack` reads consecutive components starting at zero. You can leave off
trailing components, for example to read RGB from an RGBA sample.
`set the fragment color to red, green and blue` writes opaque RGB.
Use the named channel form for an explicit alpha value.

```dynlex
import lib/shader_art.dl

set packed to [127.0, 0.0, 63.5, 1.0] as an aggregate of 4 floating-point number values
unpack packed into red, green and blue
divide red, green and blue by 127.0
set sky to [0.2, 0.4, 0.8] as an aggregate of 3 floating-point number values
blend red, green and blue toward sky by 0.25
multiply red, green and blue by 1.2
clamp red, green and blue between 0.0 and 1.0
```

`blend` comes from `lib/shader_art.dl`. A weight of zero keeps each original
channel and a weight of one takes the corresponding component from the sample.

`unpack` and grouped arithmetic come from `lib/std.dl` and also work outside
shaders. They evaluate shared inputs once before updating targets from left to right.
For example, `add x to x and y` adds the original x to both variables.
`add x and y to total` adds two values to one variable. You can also write
`subtract margin from width and height`, `increment row and column` and
`decrement lives and attempts`.

## Interpolation

Use `smooth shader interpolant` (also spelled `perspective shader interpolant`)
for perspective-correct floating-point values and `flat shader interpolant` for
values that stay constant across each primitive. Flat values come from its first
vertex. Integer interpolants must be flat. Supported types are float32, int32 and
uint32, either scalar or vectors of two through four components. Pointer, Boolean,
matrix and wider numeric interpolants produce source errors.

Both stages must agree on location, type and interpolation. Within one stage, a
name identifies one declaration and a location belongs to one name. Repeated reads
and writes with the same declaration share one interface value. Names can contain
spaces or Unicode; the compiler encodes their bytes into valid shader identifiers.

`the fragment is front facing` is a Boolean, available only in fragment shaders.
It follows the renderer's front-face convention, including when culling is disabled
for a two-sided material.

The intrinsic boundary is independent of library syntax:

```dynlex
@intrinsic("shader interpolant output", name, location, "flat", value)
@intrinsic("shader interpolant input", name, location, "flat", type)
@intrinsic("shader input", "FrontFacing")
```

Names, locations, interpolation modes and input types are compile-time values.
The output value keeps its exact type, with no implicit conversion to float.
These operations require SPIR-V output and the appropriate vertex or fragment stage.
