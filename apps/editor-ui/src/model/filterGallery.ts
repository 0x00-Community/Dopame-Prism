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
    readonly key: string
    readonly label: string
    readonly min: number
    readonly max: number
    readonly options?: readonly string[]
  }>
  readonly defaults: Readonly<Record<string, number>>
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
      { key: 'pencil_width', label: 'Pencil Width', min: 1, max: 24 },
      { key: 'stroke_pressure', label: 'Stroke Pressure', min: 0, max: 15 },
      { key: 'paper_brightness', label: 'Paper Brightness', min: 0, max: 50 },
    ],
    defaults: { pencil_width: 4, stroke_pressure: 8, paper_brightness: 25 },
  },
  {
    id: 'cutout',
    label: 'Cutout',
    category: 'Artistic',
    rows: [
      { key: 'levels', label: 'Number of Levels', min: 2, max: 8 },
      { key: 'simplicity', label: 'Edge Simplicity', min: 0, max: 10 },
      { key: 'fidelity', label: 'Edge Fidelity', min: 1, max: 3 },
    ],
    defaults: { levels: 4, simplicity: 4, fidelity: 2 },
  },
  {
    id: 'dry_brush',
    label: 'Dry Brush',
    category: 'Artistic',
    rows: [
      { key: 'brush_size', label: 'Brush Size', min: 0, max: 10 },
      { key: 'brush_detail', label: 'Brush Detail', min: 0, max: 10 },
      { key: 'texture', label: 'Texture', min: 1, max: 3 },
    ],
    defaults: { brush_size: 2, brush_detail: 8, texture: 1 },
  },
  {
    id: 'film_grain',
    label: 'Film Grain',
    category: 'Artistic',
    rows: [
      { key: 'grain', label: 'Grain', min: 0, max: 20 },
      { key: 'highlight_area', label: 'Highlight Area', min: 0, max: 20 },
      { key: 'intensity', label: 'Intensity', min: 0, max: 10 },
    ],
    defaults: { grain: 4, highlight_area: 0, intensity: 10 },
  },
  {
    id: 'fresco',
    label: 'Fresco',
    category: 'Artistic',
    rows: [
      { key: 'brush_size', label: 'Brush Size', min: 0, max: 10 },
      { key: 'brush_detail', label: 'Brush Detail', min: 0, max: 10 },
      { key: 'texture', label: 'Texture', min: 1, max: 3 },
    ],
    defaults: { brush_size: 2, brush_detail: 8, texture: 1 },
  },
  {
    id: 'neon_glow',
    label: 'Neon Glow',
    category: 'Artistic',
    rows: [
      { key: 'glow_size', label: 'Glow Size', min: -24, max: 24 },
      { key: 'glow_brightness', label: 'Glow Brightness', min: 0, max: 50 },
    ],
    defaults: { glow_size: 5, glow_brightness: 15 },
  },
  {
    id: 'paint_daubs',
    label: 'Paint Daubs',
    category: 'Artistic',
    rows: [
      { key: 'brush_size', label: 'Brush Size', min: 1, max: 50 },
      { key: 'sharpness', label: 'Sharpness', min: 0, max: 40 },
      { key: 'brush_type', label: 'Brush Type', min: 0, max: 5, options: ['Simple', 'Light Rough', 'Dark Rough', 'Wide Sharp', 'Wide Blurry', 'Sparkle'] },
    ],
    defaults: { brush_size: 8, sharpness: 7, brush_type: 0 },
  },
  {
    id: 'palette_knife',
    label: 'Palette Knife',
    category: 'Artistic',
    rows: [
      { key: 'stroke_size', label: 'Stroke Size', min: 1, max: 50 },
      { key: 'stroke_detail', label: 'Stroke Detail', min: 1, max: 3 },
      { key: 'softness', label: 'Softness', min: 0, max: 10 },
    ],
    defaults: { stroke_size: 25, stroke_detail: 3, softness: 0 },
  },
  {
    id: 'plastic_wrap',
    label: 'Plastic Wrap',
    category: 'Artistic',
    rows: [
      { key: 'highlight_strength', label: 'Highlight Strength', min: 0, max: 20 },
      { key: 'detail', label: 'Detail', min: 1, max: 15 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: { highlight_strength: 15, detail: 9, smoothness: 7 },
  },
  {
    id: 'poster_edges',
    label: 'Poster Edges',
    category: 'Artistic',
    rows: [
      { key: 'thickness', label: 'Edge Thickness', min: 0, max: 10 },
      { key: 'intensity', label: 'Edge Intensity', min: 0, max: 10 },
      { key: 'posterization', label: 'Posterization', min: 0, max: 6 },
    ],
    defaults: { thickness: 2, intensity: 1, posterization: 2 },
  },
  {
    id: 'rough_pastels',
    label: 'Rough Pastels',
    category: 'Artistic',
    rows: [
      { key: 'stroke_length', label: 'Stroke Length', min: 0, max: 40 },
      { key: 'stroke_detail', label: 'Stroke Detail', min: 1, max: 20 },
      { key: 'relief', label: 'Relief', min: 0, max: 50 },
    ],
    defaults: { stroke_length: 6, stroke_detail: 4, relief: 20 },
  },
  {
    id: 'smudge_stick',
    label: 'Smudge Stick',
    category: 'Artistic',
    rows: [
      { key: 'stroke_length', label: 'Stroke Length', min: 0, max: 10 },
      { key: 'highlight_area', label: 'Highlight Area', min: 0, max: 20 },
      { key: 'intensity', label: 'Intensity', min: 0, max: 10 },
    ],
    defaults: { stroke_length: 2, highlight_area: 0, intensity: 10 },
  },
  {
    id: 'sponge',
    label: 'Sponge',
    category: 'Artistic',
    rows: [
      { key: 'brush_size', label: 'Brush Size', min: 0, max: 10 },
      { key: 'definition', label: 'Definition', min: 0, max: 25 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: { brush_size: 2, definition: 12, smoothness: 5 },
  },
  {
    id: 'underpainting',
    label: 'Underpainting',
    category: 'Artistic',
    rows: [
      { key: 'brush_size', label: 'Brush Size', min: 0, max: 40 },
      { key: 'texture_coverage', label: 'Texture Coverage', min: 0, max: 40 },
      { key: 'relief', label: 'Relief', min: 0, max: 50 },
    ],
    defaults: { brush_size: 6, texture_coverage: 16, relief: 4 },
  },
  {
    id: 'watercolor',
    label: 'Watercolor',
    category: 'Artistic',
    rows: [
      { key: 'brush_detail', label: 'Brush Detail', min: 1, max: 14 },
      { key: 'shadow_intensity', label: 'Shadow Intensity', min: 0, max: 10 },
      { key: 'texture', label: 'Texture', min: 1, max: 3 },
    ],
    defaults: { brush_detail: 9, shadow_intensity: 1, texture: 1 },
  },
  {
    id: 'accented_edges',
    label: 'Accented Edges',
    category: 'Brush Strokes',
    rows: [
      { key: 'edge_width', label: 'Edge Width', min: 1, max: 14 },
      { key: 'edge_brightness', label: 'Edge Brightness', min: 0, max: 50 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: { edge_width: 2, edge_brightness: 38, smoothness: 5 },
  },
  {
    id: 'angled_strokes',
    label: 'Angled Strokes',
    category: 'Brush Strokes',
    rows: [
      { key: 'direction_balance', label: 'Direction Balance', min: 0, max: 100 },
      { key: 'stroke_length', label: 'Stroke Length', min: 3, max: 50 },
      { key: 'sharpness', label: 'Sharpness', min: 0, max: 10 },
    ],
    defaults: { direction_balance: 50, stroke_length: 15, sharpness: 3 },
  },
  {
    id: 'crosshatch',
    label: 'Crosshatch',
    category: 'Brush Strokes',
    rows: [
      { key: 'stroke_length', label: 'Stroke Length', min: 3, max: 50 },
      { key: 'sharpness', label: 'Sharpness', min: 0, max: 20 },
      { key: 'strength', label: 'Strength', min: 1, max: 3 },
    ],
    defaults: { stroke_length: 9, sharpness: 6, strength: 1 },
  },
  {
    id: 'dark_strokes',
    label: 'Dark Strokes',
    category: 'Brush Strokes',
    rows: [
      { key: 'balance', label: 'Balance', min: 0, max: 10 },
      { key: 'black_intensity', label: 'Black Intensity', min: 0, max: 10 },
      { key: 'white_intensity', label: 'White Intensity', min: 0, max: 10 },
    ],
    defaults: { balance: 5, black_intensity: 6, white_intensity: 2 },
  },
  {
    id: 'ink_outlines',
    label: 'Ink Outlines',
    category: 'Brush Strokes',
    rows: [
      { key: 'stroke_length', label: 'Stroke Length', min: 1, max: 50 },
      { key: 'dark', label: 'Dark Intensity', min: 0, max: 50 },
      { key: 'light', label: 'Light Intensity', min: 0, max: 50 },
    ],
    defaults: { stroke_length: 4, dark: 20, light: 10 },
  },
  {
    id: 'spatter',
    label: 'Spatter',
    category: 'Brush Strokes',
    rows: [
      { key: 'spray_radius', label: 'Spray Radius', min: 0, max: 25 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: { spray_radius: 10, smoothness: 5 },
  },
  {
    id: 'sprayed_strokes',
    label: 'Sprayed Strokes',
    category: 'Brush Strokes',
    rows: [
      { key: 'stroke_length', label: 'Stroke Length', min: 0, max: 20 },
      { key: 'spray_radius', label: 'Spray Radius', min: 0, max: 25 },
      { key: 'direction', label: 'Stroke Direction', min: 0, max: 3, options: ['Right Diagonal', 'Horizontal', 'Left Diagonal', 'Vertical'] },
    ],
    defaults: { stroke_length: 12, spray_radius: 7, direction: 0 },
  },
  {
    id: 'sumi_e',
    label: 'Sumi-e',
    category: 'Brush Strokes',
    rows: [
      { key: 'stroke_width', label: 'Stroke Width', min: 3, max: 15 },
      { key: 'stroke_pressure', label: 'Stroke Pressure', min: 0, max: 15 },
      { key: 'contrast', label: 'Contrast', min: 0, max: 40 },
    ],
    defaults: { stroke_width: 10, stroke_pressure: 2, contrast: 16 },
  },
  {
    id: 'diffuse_glow',
    label: 'Diffuse Glow',
    category: 'Distort',
    rows: [
      { key: 'graininess', label: 'Graininess', min: 0, max: 10 },
      { key: 'glow_amount', label: 'Glow Amount', min: 0, max: 20 },
      { key: 'clear_amount', label: 'Clear Amount', min: 0, max: 20 },
    ],
    defaults: { graininess: 6, glow_amount: 10, clear_amount: 15 },
  },
  {
    id: 'glass',
    label: 'Glass',
    category: 'Distort',
    rows: [
      { key: 'distortion', label: 'Distortion', min: 0, max: 20 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 15 },
      { key: 'scaling', label: 'Scaling', min: 50, max: 200 },
    ],
    defaults: { distortion: 5, smoothness: 3, scaling: 100 },
  },
  {
    id: 'ocean_ripple',
    label: 'Ocean Ripple',
    category: 'Distort',
    rows: [
      { key: 'ripple_size', label: 'Ripple Size', min: 1, max: 15 },
      { key: 'ripple_magnitude', label: 'Ripple Magnitude', min: 0, max: 20 },
    ],
    defaults: { ripple_size: 9, ripple_magnitude: 9 },
  },
  {
    id: 'bas_relief',
    label: 'Bas Relief',
    category: 'Sketch',
    rows: [
      { key: 'detail', label: 'Detail', min: 1, max: 15 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 15 },
      { key: 'light', label: 'Light', min: 0, max: 7, options: LIGHT },
    ],
    defaults: { detail: 13, smoothness: 3, light: 0 },
  },
  {
    id: 'chalk_charcoal',
    label: 'Chalk & Charcoal',
    category: 'Sketch',
    rows: [
      { key: 'charcoal_area', label: 'Charcoal Area', min: 0, max: 20 },
      { key: 'chalk_area', label: 'Chalk Area', min: 0, max: 20 },
      { key: 'pressure', label: 'Stroke Pressure', min: 0, max: 5 },
    ],
    defaults: { charcoal_area: 6, chalk_area: 6, pressure: 1 },
  },
  {
    id: 'charcoal',
    label: 'Charcoal',
    category: 'Sketch',
    rows: [
      { key: 'thickness', label: 'Charcoal Thickness', min: 1, max: 7 },
      { key: 'detail', label: 'Detail', min: 0, max: 5 },
      { key: 'balance', label: 'Light/Dark Balance', min: 0, max: 100 },
    ],
    defaults: { thickness: 1, detail: 5, balance: 50 },
  },
  {
    id: 'chrome',
    label: 'Chrome',
    category: 'Sketch',
    rows: [
      { key: 'detail', label: 'Detail', min: 0, max: 10 },
      { key: 'smoothness', label: 'Smoothness', min: 0, max: 10 },
    ],
    defaults: { detail: 4, smoothness: 7 },
  },
  {
    id: 'conte_crayon',
    label: 'Conte Crayon',
    category: 'Sketch',
    rows: [
      { key: 'foreground_level', label: 'Foreground Level', min: 1, max: 15 },
      { key: 'background_level', label: 'Background Level', min: 1, max: 15 },
    ],
    defaults: { foreground_level: 11, background_level: 7 },
  },
  {
    id: 'graphic_pen',
    label: 'Graphic Pen',
    category: 'Sketch',
    rows: [
      { key: 'stroke_length', label: 'Stroke Length', min: 1, max: 15 },
      { key: 'balance', label: 'Light/Dark Balance', min: 0, max: 100 },
      { key: 'direction', label: 'Stroke Direction', min: 0, max: 3, options: ['Right Diagonal', 'Horizontal', 'Left Diagonal', 'Vertical'] },
    ],
    defaults: { stroke_length: 15, balance: 50, direction: 0 },
  },
  {
    id: 'halftone_pattern',
    label: 'Halftone Pattern',
    category: 'Sketch',
    rows: [
      { key: 'size', label: 'Size', min: 1, max: 12 },
      { key: 'contrast', label: 'Contrast', min: 0, max: 50 },
      { key: 'pattern', label: 'Pattern Type', min: 0, max: 2, options: ['Dot', 'Circle', 'Line'] },
    ],
    defaults: { size: 1, contrast: 5, pattern: 0 },
  },
  {
    id: 'note_paper',
    label: 'Note Paper',
    category: 'Sketch',
    rows: [
      { key: 'image_balance', label: 'Image Balance', min: 0, max: 50 },
      { key: 'graininess', label: 'Graininess', min: 0, max: 20 },
      { key: 'relief', label: 'Relief', min: 0, max: 25 },
    ],
    defaults: { image_balance: 25, graininess: 10, relief: 11 },
  },
  {
    id: 'photocopy',
    label: 'Photocopy',
    category: 'Sketch',
    rows: [
      { key: 'detail', label: 'Detail', min: 1, max: 24 },
      { key: 'darkness', label: 'Darkness', min: 1, max: 50 },
    ],
    defaults: { detail: 7, darkness: 8 },
  },
  {
    id: 'plaster',
    label: 'Plaster',
    category: 'Sketch',
    rows: [
      { key: 'image_balance', label: 'Image Balance', min: 0, max: 50 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 15 },
      { key: 'light', label: 'Light', min: 0, max: 7, options: LIGHT },
    ],
    defaults: { image_balance: 20, smoothness: 2, light: 4 },
  },
  {
    id: 'reticulation',
    label: 'Reticulation',
    category: 'Sketch',
    rows: [
      { key: 'density', label: 'Density', min: 0, max: 50 },
      { key: 'foreground_level', label: 'Foreground Level', min: 0, max: 50 },
      { key: 'background_level', label: 'Background Level', min: 0, max: 50 },
    ],
    defaults: { density: 12, foreground_level: 40, background_level: 5 },
  },
  {
    id: 'stamp',
    label: 'Stamp',
    category: 'Sketch',
    rows: [
      { key: 'light_dark_balance', label: 'Light/Dark Balance', min: 0, max: 50 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 50 },
    ],
    defaults: { light_dark_balance: 25, smoothness: 5 },
  },
  {
    id: 'torn_edges',
    label: 'Torn Edges',
    category: 'Sketch',
    rows: [
      { key: 'image_balance', label: 'Image Balance', min: 0, max: 50 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 15 },
      { key: 'contrast', label: 'Contrast', min: 1, max: 25 },
    ],
    defaults: { image_balance: 25, smoothness: 11, contrast: 17 },
  },
  {
    id: 'water_paper',
    label: 'Water Paper',
    category: 'Sketch',
    rows: [
      { key: 'fiber_length', label: 'Fiber Length', min: 3, max: 50 },
      { key: 'brightness', label: 'Brightness', min: 0, max: 100 },
      { key: 'contrast', label: 'Contrast', min: 0, max: 100 },
    ],
    defaults: { fiber_length: 15, brightness: 60, contrast: 80 },
  },
  {
    id: 'craquelure',
    label: 'Craquelure',
    category: 'Texture',
    rows: [
      { key: 'crack_spacing', label: 'Crack Spacing', min: 2, max: 100 },
      { key: 'crack_depth', label: 'Crack Depth', min: 0, max: 10 },
      { key: 'crack_brightness', label: 'Crack Brightness', min: 0, max: 10 },
    ],
    defaults: { crack_spacing: 15, crack_depth: 6, crack_brightness: 9 },
  },
  {
    id: 'grain',
    label: 'Grain',
    category: 'Texture',
    rows: [
      { key: 'intensity', label: 'Intensity', min: 0, max: 100 },
      { key: 'contrast', label: 'Contrast', min: 0, max: 100 },
    ],
    defaults: { intensity: 40, contrast: 50 },
  },
  {
    id: 'mosaic_tiles',
    label: 'Mosaic Tiles',
    category: 'Texture',
    rows: [
      { key: 'tile_size', label: 'Tile Size', min: 2, max: 100 },
      { key: 'grout_width', label: 'Grout Width', min: 1, max: 15 },
      { key: 'lighten_grout', label: 'Lighten Grout', min: 0, max: 10 },
    ],
    defaults: { tile_size: 12, grout_width: 3, lighten_grout: 9 },
  },
  {
    id: 'patchwork',
    label: 'Patchwork',
    category: 'Texture',
    rows: [
      { key: 'square_size', label: 'Square Size', min: 0, max: 10 },
      { key: 'relief', label: 'Relief', min: 0, max: 25 },
    ],
    defaults: { square_size: 4, relief: 8 },
  },
  {
    id: 'stained_glass',
    label: 'Stained Glass',
    category: 'Texture',
    rows: [
      { key: 'cell_size', label: 'Cell Size', min: 2, max: 50 },
      { key: 'border_thickness', label: 'Border Thickness', min: 1, max: 20 },
      { key: 'light_intensity', label: 'Light Intensity', min: 0, max: 10 },
    ],
    defaults: { cell_size: 10, border_thickness: 4, light_intensity: 3 },
  },
  {
    id: 'texturizer',
    label: 'Texturizer',
    category: 'Texture',
    rows: [
      { key: 'scaling', label: 'Scaling', min: 50, max: 200 },
      { key: 'relief', label: 'Relief', min: 0, max: 50 },
      { key: 'texture', label: 'Texture', min: 0, max: 3, options: ['Brick', 'Burlap', 'Canvas', 'Sandstone'] },
    ],
    defaults: { scaling: 100, relief: 4, texture: 2 },
  },
  {
    id: 'glowing_edges',
    label: 'Glowing Edges',
    category: 'Stylize',
    rows: [
      { key: 'width', label: 'Edge Width', min: 1, max: 14 },
      { key: 'brightness', label: 'Edge Brightness', min: 0, max: 20 },
      { key: 'smoothness', label: 'Smoothness', min: 1, max: 15 },
    ],
    defaults: { width: 2, brightness: 6, smoothness: 5 },
  },
]
