export type Effect =
  | 'cutout'
  | 'poster_edges'
  | 'glowing_edges'
  | 'photocopy'
  | 'grain'
  | 'ink_outlines'
  | 'glass'
  | 'ocean_ripple'
  | 'diffuse_glow'
  | 'stamp'
  | 'torn_edges'
  | 'reticulation'
  | 'note_paper'
  | 'film_grain'
  | 'dry_brush'
  | 'plastic_wrap'
  | 'watercolor'
  | 'accented_edges'
  | 'dark_strokes'
  | 'spatter'
  | 'crosshatch'
  | 'stained_glass'
  | 'craquelure'
  | 'mosaic_tiles'
  | 'patchwork'
  | 'charcoal'
  | 'chalk_charcoal'
  | 'bas_relief'
  | 'chrome'
  | 'paint_daubs'
  | 'palette_knife'
  | 'sponge'
  | 'neon_glow'
  | 'graphic_pen'
  | 'halftone_pattern'
  | 'plaster'
  | 'water_paper'
  | 'conte_crayon'
  | 'angled_strokes'
  | 'sprayed_strokes'
  | 'sumi_e'
  | 'colored_pencil'
  | 'fresco'
  | 'rough_pastels'
  | 'smudge_stick'
  | 'underpainting'
  | 'texturizer'

interface EffectDef {
  readonly id: Effect
  readonly label: string
  readonly category: string
  readonly rows: ReadonlyArray<{
    readonly label: string
    readonly min: number
    readonly max: number
    readonly options?: readonly string[]
  }>
  readonly defaults: readonly [number, number, number]
}

export const SKETCH_COLORED: readonly Effect[] = [
  'stamp',
  'torn_edges',
  'reticulation',
  'note_paper',
  'charcoal',
  'chalk_charcoal',
  'bas_relief',
  'graphic_pen',
  'halftone_pattern',
  'plaster',
  'conte_crayon',
]

const LIGHT = ['Bottom', 'Bottom Left', 'Left', 'Top Left', 'Top', 'Top Right', 'Right', 'Bottom Right']

export const EFFECTS: readonly EffectDef[] = [
  {
    id: 'colored_pencil',
    label: 'Colored Pencil',
    category: 'Artistic',
    rows: [
      { label: 'Pencil Width', min: 1, max: 24 },
      { label: 'Stroke Pressure', min: 0, max: 15 },
      { label: 'Paper Brightness', min: 0, max: 50 },
    ],
    defaults: [4, 8, 25],
  },
  {
    id: 'cutout',
    label: 'Cutout',
    category: 'Artistic',
    rows: [
      { label: 'Number of Levels', min: 2, max: 8 },
      { label: 'Edge Simplicity', min: 0, max: 10 },
      { label: 'Edge Fidelity', min: 1, max: 3 },
    ],
    defaults: [4, 4, 2],
  },
  {
    id: 'dry_brush',
    label: 'Dry Brush',
    category: 'Artistic',
    rows: [
      { label: 'Brush Size', min: 0, max: 10 },
      { label: 'Brush Detail', min: 0, max: 10 },
      { label: 'Texture', min: 1, max: 3 },
    ],
    defaults: [2, 8, 1],
  },
  {
    id: 'film_grain',
    label: 'Film Grain',
    category: 'Artistic',
    rows: [
      { label: 'Grain', min: 0, max: 20 },
      { label: 'Highlight Area', min: 0, max: 20 },
      { label: 'Intensity', min: 0, max: 10 },
    ],
    defaults: [4, 0, 10],
  },
  {
    id: 'fresco',
    label: 'Fresco',
    category: 'Artistic',
    rows: [
      { label: 'Brush Size', min: 0, max: 10 },
      { label: 'Brush Detail', min: 0, max: 10 },
      { label: 'Texture', min: 1, max: 3 },
    ],
    defaults: [2, 8, 1],
  },
  {
    id: 'neon_glow',
    label: 'Neon Glow',
    category: 'Artistic',
    rows: [
      { label: 'Glow Size', min: -24, max: 24 },
      { label: 'Glow Brightness', min: 0, max: 50 },
    ],
    defaults: [5, 15, 0],
  },
  {
    id: 'paint_daubs',
    label: 'Paint Daubs',
    category: 'Artistic',
    rows: [
      { label: 'Brush Size', min: 1, max: 50 },
      { label: 'Sharpness', min: 0, max: 40 },
      { label: 'Brush Type', min: 0, max: 5, options: ['Simple', 'Light Rough', 'Dark Rough', 'Wide Sharp', 'Wide Blurry', 'Sparkle'] },
    ],
    defaults: [8, 7, 0],
  },
  {
    id: 'palette_knife',
    label: 'Palette Knife',
    category: 'Artistic',
    rows: [
      { label: 'Stroke Size', min: 1, max: 50 },
      { label: 'Stroke Detail', min: 1, max: 3 },
      { label: 'Softness', min: 0, max: 10 },
    ],
    defaults: [25, 3, 0],
  },
  {
    id: 'plastic_wrap',
    label: 'Plastic Wrap',
    category: 'Artistic',
    rows: [
      { label: 'Highlight Strength', min: 0, max: 20 },
      { label: 'Detail', min: 1, max: 15 },
      { label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: [15, 9, 7],
  },
  {
    id: 'poster_edges',
    label: 'Poster Edges',
    category: 'Artistic',
    rows: [
      { label: 'Edge Thickness', min: 0, max: 10 },
      { label: 'Edge Intensity', min: 0, max: 10 },
      { label: 'Posterization', min: 0, max: 6 },
    ],
    defaults: [2, 1, 2],
  },
  {
    id: 'rough_pastels',
    label: 'Rough Pastels',
    category: 'Artistic',
    rows: [
      { label: 'Stroke Length', min: 0, max: 40 },
      { label: 'Stroke Detail', min: 1, max: 20 },
      { label: 'Relief', min: 0, max: 50 },
    ],
    defaults: [6, 4, 20],
  },
  {
    id: 'smudge_stick',
    label: 'Smudge Stick',
    category: 'Artistic',
    rows: [
      { label: 'Stroke Length', min: 0, max: 10 },
      { label: 'Highlight Area', min: 0, max: 20 },
      { label: 'Intensity', min: 0, max: 10 },
    ],
    defaults: [2, 0, 10],
  },
  {
    id: 'sponge',
    label: 'Sponge',
    category: 'Artistic',
    rows: [
      { label: 'Brush Size', min: 0, max: 10 },
      { label: 'Definition', min: 0, max: 25 },
      { label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: [2, 12, 5],
  },
  {
    id: 'underpainting',
    label: 'Underpainting',
    category: 'Artistic',
    rows: [
      { label: 'Brush Size', min: 0, max: 40 },
      { label: 'Texture Coverage', min: 0, max: 40 },
      { label: 'Relief', min: 0, max: 50 },
    ],
    defaults: [6, 16, 4],
  },
  {
    id: 'watercolor',
    label: 'Watercolor',
    category: 'Artistic',
    rows: [
      { label: 'Brush Detail', min: 1, max: 14 },
      { label: 'Shadow Intensity', min: 0, max: 10 },
      { label: 'Texture', min: 1, max: 3 },
    ],
    defaults: [9, 1, 1],
  },
  {
    id: 'accented_edges',
    label: 'Accented Edges',
    category: 'Brush Strokes',
    rows: [
      { label: 'Edge Width', min: 1, max: 14 },
      { label: 'Edge Brightness', min: 0, max: 50 },
      { label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: [2, 38, 5],
  },
  {
    id: 'angled_strokes',
    label: 'Angled Strokes',
    category: 'Brush Strokes',
    rows: [
      { label: 'Direction Balance', min: 0, max: 100 },
      { label: 'Stroke Length', min: 3, max: 50 },
      { label: 'Sharpness', min: 0, max: 10 },
    ],
    defaults: [50, 15, 3],
  },
  {
    id: 'crosshatch',
    label: 'Crosshatch',
    category: 'Brush Strokes',
    rows: [
      { label: 'Stroke Length', min: 3, max: 50 },
      { label: 'Sharpness', min: 0, max: 20 },
      { label: 'Strength', min: 1, max: 3 },
    ],
    defaults: [9, 6, 1],
  },
  {
    id: 'dark_strokes',
    label: 'Dark Strokes',
    category: 'Brush Strokes',
    rows: [
      { label: 'Balance', min: 0, max: 10 },
      { label: 'Black Intensity', min: 0, max: 10 },
      { label: 'White Intensity', min: 0, max: 10 },
    ],
    defaults: [5, 6, 2],
  },
  {
    id: 'ink_outlines',
    label: 'Ink Outlines',
    category: 'Brush Strokes',
    rows: [
      { label: 'Stroke Length', min: 1, max: 50 },
      { label: 'Dark Intensity', min: 0, max: 50 },
      { label: 'Light Intensity', min: 0, max: 50 },
    ],
    defaults: [4, 20, 10],
  },
  {
    id: 'spatter',
    label: 'Spatter',
    category: 'Brush Strokes',
    rows: [
      { label: 'Spray Radius', min: 0, max: 25 },
      { label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: [10, 5, 0],
  },
  {
    id: 'sprayed_strokes',
    label: 'Sprayed Strokes',
    category: 'Brush Strokes',
    rows: [
      { label: 'Stroke Length', min: 0, max: 20 },
      { label: 'Spray Radius', min: 0, max: 25 },
      { label: 'Stroke Direction', min: 0, max: 3, options: ['Right Diagonal', 'Horizontal', 'Left Diagonal', 'Vertical'] },
    ],
    defaults: [12, 7, 0],
  },
  {
    id: 'sumi_e',
    label: 'Sumi-e',
    category: 'Brush Strokes',
    rows: [
      { label: 'Stroke Width', min: 3, max: 15 },
      { label: 'Stroke Pressure', min: 0, max: 15 },
      { label: 'Contrast', min: 0, max: 40 },
    ],
    defaults: [10, 2, 16],
  },
  {
    id: 'diffuse_glow',
    label: 'Diffuse Glow',
    category: 'Distort',
    rows: [
      { label: 'Graininess', min: 0, max: 10 },
      { label: 'Glow Amount', min: 0, max: 20 },
      { label: 'Clear Amount', min: 0, max: 20 },
    ],
    defaults: [6, 10, 15],
  },
  {
    id: 'glass',
    label: 'Glass',
    category: 'Distort',
    rows: [
      { label: 'Distortion', min: 0, max: 20 },
      { label: 'Smoothness', min: 1, max: 15 },
      { label: 'Scaling', min: 50, max: 200 },
    ],
    defaults: [5, 3, 100],
  },
  {
    id: 'ocean_ripple',
    label: 'Ocean Ripple',
    category: 'Distort',
    rows: [
      { label: 'Ripple Size', min: 1, max: 15 },
      { label: 'Ripple Magnitude', min: 0, max: 20 },
    ],
    defaults: [9, 9, 0],
  },
  {
    id: 'bas_relief',
    label: 'Bas Relief',
    category: 'Sketch',
    rows: [
      { label: 'Detail', min: 1, max: 15 },
      { label: 'Smoothness', min: 1, max: 15 },
      { label: 'Light', min: 0, max: 7, options: LIGHT },
    ],
    defaults: [13, 3, 0],
  },
  {
    id: 'chalk_charcoal',
    label: 'Chalk & Charcoal',
    category: 'Sketch',
    rows: [
      { label: 'Charcoal Area', min: 0, max: 20 },
      { label: 'Chalk Area', min: 0, max: 20 },
      { label: 'Stroke Pressure', min: 0, max: 5 },
    ],
    defaults: [6, 6, 1],
  },
  {
    id: 'charcoal',
    label: 'Charcoal',
    category: 'Sketch',
    rows: [
      { label: 'Charcoal Thickness', min: 1, max: 7 },
      { label: 'Detail', min: 0, max: 5 },
      { label: 'Light/Dark Balance', min: 0, max: 100 },
    ],
    defaults: [1, 5, 50],
  },
  {
    id: 'chrome',
    label: 'Chrome',
    category: 'Sketch',
    rows: [
      { label: 'Detail', min: 0, max: 10 },
      { label: 'Smoothness', min: 0, max: 10 },
    ],
    defaults: [4, 7, 0],
  },
  {
    id: 'conte_crayon',
    label: 'Conte Crayon',
    category: 'Sketch',
    rows: [
      { label: 'Foreground Level', min: 1, max: 15 },
      { label: 'Background Level', min: 1, max: 15 },
    ],
    defaults: [11, 7, 0],
  },
  {
    id: 'graphic_pen',
    label: 'Graphic Pen',
    category: 'Sketch',
    rows: [
      { label: 'Stroke Length', min: 1, max: 15 },
      { label: 'Light/Dark Balance', min: 0, max: 100 },
      {
        label: 'Stroke Direction',
        min: 0,
        max: 3,
        options: ['Right Diagonal', 'Horizontal', 'Left Diagonal', 'Vertical'],
      },
    ],
    defaults: [15, 50, 0],
  },
  {
    id: 'halftone_pattern',
    label: 'Halftone Pattern',
    category: 'Sketch',
    rows: [
      { label: 'Size', min: 1, max: 12 },
      { label: 'Contrast', min: 0, max: 50 },
      {
        label: 'Pattern Type',
        min: 0,
        max: 2,
        options: ['Dot', 'Circle', 'Line'],
      },
    ],
    defaults: [1, 5, 0],
  },
  {
    id: 'note_paper',
    label: 'Note Paper',
    category: 'Sketch',
    rows: [
      { label: 'Image Balance', min: 0, max: 50 },
      { label: 'Graininess', min: 0, max: 20 },
      { label: 'Relief', min: 0, max: 25 },
    ],
    defaults: [25, 10, 11],
  },
  {
    id: 'photocopy',
    label: 'Photocopy',
    category: 'Sketch',
    rows: [
      { label: 'Detail', min: 1, max: 24 },
      { label: 'Darkness', min: 1, max: 50 },
    ],
    defaults: [7, 8, 0],
  },
  {
    id: 'plaster',
    label: 'Plaster',
    category: 'Sketch',
    rows: [
      { label: 'Image Balance', min: 0, max: 50 },
      { label: 'Smoothness', min: 1, max: 15 },
      { label: 'Light', min: 0, max: 7, options: LIGHT },
    ],
    defaults: [20, 2, 4],
  },
  {
    id: 'reticulation',
    label: 'Reticulation',
    category: 'Sketch',
    rows: [
      { label: 'Density', min: 0, max: 50 },
      { label: 'Foreground Level', min: 0, max: 50 },
      { label: 'Background Level', min: 0, max: 50 },
    ],
    defaults: [12, 40, 5],
  },
  {
    id: 'stamp',
    label: 'Stamp',
    category: 'Sketch',
    rows: [
      { label: 'Light/Dark Balance', min: 0, max: 50 },
      { label: 'Smoothness', min: 1, max: 50 },
    ],
    defaults: [25, 5, 0],
  },
  {
    id: 'torn_edges',
    label: 'Torn Edges',
    category: 'Sketch',
    rows: [
      { label: 'Image Balance', min: 0, max: 50 },
      { label: 'Smoothness', min: 1, max: 15 },
      { label: 'Contrast', min: 1, max: 25 },
    ],
    defaults: [25, 11, 17],
  },
  {
    id: 'water_paper',
    label: 'Water Paper',
    category: 'Sketch',
    rows: [
      { label: 'Fiber Length', min: 3, max: 50 },
      { label: 'Brightness', min: 0, max: 100 },
      { label: 'Contrast', min: 0, max: 100 },
    ],
    defaults: [15, 60, 80],
  },
  {
    id: 'craquelure',
    label: 'Craquelure',
    category: 'Texture',
    rows: [
      { label: 'Crack Spacing', min: 2, max: 100 },
      { label: 'Crack Depth', min: 0, max: 10 },
      { label: 'Crack Brightness', min: 0, max: 10 },
    ],
    defaults: [15, 6, 9],
  },
  {
    id: 'grain',
    label: 'Grain',
    category: 'Texture',
    rows: [
      { label: 'Intensity', min: 0, max: 100 },
      { label: 'Contrast', min: 0, max: 100 },
    ],
    defaults: [40, 50, 0],
  },
  {
    id: 'mosaic_tiles',
    label: 'Mosaic Tiles',
    category: 'Texture',
    rows: [
      { label: 'Tile Size', min: 2, max: 100 },
      { label: 'Grout Width', min: 1, max: 15 },
      { label: 'Lighten Grout', min: 0, max: 10 },
    ],
    defaults: [12, 3, 9],
  },
  {
    id: 'patchwork',
    label: 'Patchwork',
    category: 'Texture',
    rows: [
      { label: 'Square Size', min: 0, max: 10 },
      { label: 'Relief', min: 0, max: 25 },
    ],
    defaults: [4, 8, 0],
  },
  {
    id: 'stained_glass',
    label: 'Stained Glass',
    category: 'Texture',
    rows: [
      { label: 'Cell Size', min: 2, max: 50 },
      { label: 'Border Thickness', min: 1, max: 20 },
      { label: 'Light Intensity', min: 0, max: 10 },
    ],
    defaults: [10, 4, 3],
  },
  {
    id: 'texturizer',
    label: 'Texturizer',
    category: 'Texture',
    rows: [
      { label: 'Scaling', min: 50, max: 200 },
      { label: 'Relief', min: 0, max: 50 },
      { label: 'Texture', min: 0, max: 3, options: ['Brick', 'Burlap', 'Canvas', 'Sandstone'] },
    ],
    defaults: [100, 4, 2],
  },
  {
    id: 'glowing_edges',
    label: 'Glowing Edges',
    category: 'Stylize',
    rows: [
      { label: 'Edge Width', min: 1, max: 14 },
      { label: 'Edge Brightness', min: 0, max: 20 },
      { label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: [2, 6, 5],
  },
]
