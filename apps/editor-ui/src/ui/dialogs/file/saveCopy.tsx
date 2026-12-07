import * as actions from '../../../actions/index.ts'
import { bitDepth } from '../../../model/colorProfile.ts'
import { exportOutcome, outcomeText } from '../../../model/exportOutcome.ts'
import { netpbmFormat, type NetpbmFormat } from '../../../formats/fileNames.ts'
import type { ExportFormat } from '../../../model/types.ts'
import { useDoc } from '../../../state/store.ts'
import { Check, Dropdown, Field, NumberField, Slider } from '../../widgets/widgets.tsx'
import { DialogFrame, close } from '../frame.tsx'
import { useDialogValues } from '../../hooks/sticky.ts'

type CopyFormat = Exclude<ExportFormat, NetpbmFormat> | 'pdf' | 'netpbm'
type TgaBits = '16' | '24' | '32'
type NetpbmType = 'standard' | 'pam'
type Encoding = 'binary' | 'ascii'
type RawOrder = 'interleaved' | 'planar'
type ByteOrder = 'mac' | 'ibm'

const FORMATS: readonly { id: CopyFormat; label: string; note: string }[] = [
  { id: 'psd', label: 'Photoshop (*.PSD)', note: 'Layers, masks, styles, channels and paths are kept.' },
  { id: 'psb', label: 'Large Document Format (*.PSB)', note: 'Layers, masks, styles, channels and paths are kept, in the large-document variant of PSD.' },
  { id: 'bmp', label: 'BMP (*.BMP)', note: '24-bit; the image is flattened over white.' },
  { id: 'gif', label: 'GIF (*.GIF)', note: '256 colours with dithering; transparency is kept.' },
  { id: 'jpeg', label: 'JPEG (*.JPG)', note: 'Flattened over white; no transparency.' },
  { id: 'pdf', label: 'Photoshop PDF (*.PDF)', note: 'One page at the document size (72 ppi = 1 pt per pixel), the flattened image embedded as JPEG at 8 bits per channel.' },
  { id: 'png', label: 'PNG (*.PNG)', note: 'Flattened with transparency.' },
  { id: 'netpbm', label: 'Portable Bit Map (*.PBM;*.PGM;*.PPM;*.PAM)', note: 'Flattened, 16 bits per channel when the document is. Standard picks PBM, PGM or PPM from the image mode and flattens transparency over white (PBM thresholds at 50%); Portable Any Map keeps transparency.' },
  { id: 'raw', label: 'Photoshop Raw (*.RAW)', note: 'Flattened over white; only the channel samples are written, so the width, height, channel count and depth are needed to open it again. Alpha channels follow the color channels.' },
  { id: 'tga', label: 'Targa (*.TGA)', note: 'Flattened, 8 bits per channel. 32 bits/pixel keeps transparency; 16 and 24 flatten it over white (16 keeps it as one bit). Grayscale documents are saved as 8-bit grayscale.' },
  { id: 'tiff', label: 'TIFF (*.TIF)', note: 'Flattened RGBA, uncompressed, with the colour profile; 16 bits per channel when the document is.' },
]

const TGA_BITS: readonly { id: TgaBits; label: string }[] = [
  { id: '16', label: '16 bits/pixel' },
  { id: '24', label: '24 bits/pixel' },
  { id: '32', label: '32 bits/pixel' },
]

const NETPBM_TYPES: readonly { id: NetpbmType; label: string }[] = [
  { id: 'standard', label: 'Standard (PBM/PGM/PPM)' },
  { id: 'pam', label: 'Portable Any Map (PAM)' },
]

const ENCODINGS: readonly { id: Encoding; label: string }[] = [
  { id: 'binary', label: 'Binary' },
  { id: 'ascii', label: 'ASCII' },
]

const RAW_ORDERS: readonly { id: RawOrder; label: string }[] = [
  { id: 'interleaved', label: 'Interleaved Order' },
  { id: 'planar', label: 'Non-interleaved Order' },
]

const BYTE_ORDERS: readonly { id: ByteOrder; label: string }[] = [
  { id: 'mac', label: 'Mac' },
  { id: 'ibm', label: 'IBM PC' },
]

const PROFILE_FORMATS: readonly CopyFormat[] = ['png', 'jpeg', 'tiff']

export function SaveCopyDialog() {
  const doc = useDoc()
  const keep = useDialogValues()
  const [format, setFormat] = keep<CopyFormat>('psd')
  const [quality, setQuality] = keep(90)
  const [embed, setEmbed] = keep(true)
  const [tgaBits, setTgaBits] = keep<TgaBits>('24')
  const [rle, setRle] = keep(false)
  const [netpbmType, setNetpbmType] = keep<NetpbmType>('standard')
  const [encoding, setEncoding] = keep<Encoding>('binary')
  const [header, setHeader] = keep(0)
  const [rawOrder, setRawOrder] = keep<RawOrder>('interleaved')
  const [byteOrder, setByteOrder] = keep<ByteOrder>('mac')
  const [alphas, setAlphas] = keep(true)
  const deep = bitDepth(doc?.snapshot.color) === 16
  const hasAlphas = (doc?.snapshot.channels ?? []).some((c) => !c.quick_mask)
  const info = FORMATS.find((f) => f.id === format)!
  const gray = doc?.snapshot.color_mode === 'gray' || doc?.snapshot.color_mode === 'bitmap'
  const written = format === 'netpbm' ? netpbmFormat(doc?.snapshot.color_mode, netpbmType === 'pam') : format
  const outcome = exportOutcome({
    format: written,
    depth: bitDepth(doc?.snapshot.color),
    profile: doc?.snapshot.color?.profile,
    convertSrgb: format === 'pdf',
    embedProfile: format === 'psd' || format === 'psb' || format === 'pdf' || (PROFILE_FORMATS.includes(format) && embed),
    options: { tgaBits: Number(tgaBits), gray, bitmap: doc?.snapshot.color_mode === 'bitmap' },
  })
  const ok = () => {
    close()
    if (format === 'netpbm') {
      const pam = netpbmType === 'pam'
      void actions.saveCopy(netpbmFormat(doc?.snapshot.color_mode, pam), quality, embed, { ascii: !pam && encoding === 'ascii' })
      return
    }
    if (format === 'raw') {
      void actions.saveCopy(format, quality, embed, { raw_header: header, interleaved: rawOrder === 'interleaved', byte_order: byteOrder, alpha_channels: alphas })
      return
    }
    void actions.saveCopy(format, quality, embed, format === 'tga' ? { tga_bits: Number(tgaBits) as 16 | 24 | 32, rle } : {})
  }
  return (
    <DialogFrame title="Save a Copy" body="dialog-body column adjust" buttons={{ ok: { label: 'Save', run: ok } }}>
      <Field label="Format:">
        <Dropdown<CopyFormat> value={format} options={FORMATS.map((f) => ({ id: f.id, label: f.label }))} width={270} onChange={setFormat} />
      </Field>
      {format === 'jpeg' || format === 'pdf' ? (
        <Field label="Quality:">
          <Slider value={quality} min={1} max={100} format={(v) => `${v}%`} onChange={setQuality} width={150} />
        </Field>
      ) : null}
      {format === 'tga' ? (
        <>
          {gray ? null : (
            <Field label="Resolution:">
              <Dropdown<TgaBits> value={tgaBits} options={TGA_BITS} width={150} onChange={setTgaBits} />
            </Field>
          )}
          <Check label="Compress (RLE)" checked={rle} onChange={setRle} />
        </>
      ) : null}
      {format === 'netpbm' ? (
        <>
          <Field label="File Type:">
            <Dropdown<NetpbmType> value={netpbmType} options={NETPBM_TYPES} width={190} onChange={setNetpbmType} />
          </Field>
          {netpbmType === 'standard' ? (
            <Field label="Encoding:">
              <Dropdown<Encoding> value={encoding} options={ENCODINGS} width={150} onChange={setEncoding} />
            </Field>
          ) : null}
        </>
      ) : null}
      {format === 'raw' ? (
        <>
          <Field label="Header:">
            <NumberField value={header} min={0} max={65536} unit="bytes" width={80} onChange={(v) => setHeader(Math.round(v))} />
          </Field>
          <Field label="Save Channels in:">
            <Dropdown<RawOrder> value={rawOrder} options={RAW_ORDERS} width={190} onChange={setRawOrder} />
          </Field>
          {deep ? (
            <Field label="Byte Order:">
              <Dropdown<ByteOrder> value={byteOrder} options={BYTE_ORDERS} width={150} onChange={setByteOrder} />
            </Field>
          ) : null}
          {hasAlphas ? <Check label="Alpha Channels" checked={alphas} onChange={setAlphas} /> : null}
        </>
      ) : null}
      {PROFILE_FORMATS.includes(format) ? <Check label="Embed Color Profile" checked={embed} onChange={setEmbed} /> : null}
      <span className={`muted export-outcome${outcome.narrowed ? ' export-narrowed' : ''}`} data-testid="export-outcome">
        Writes {outcomeText(outcome)}.
      </span>
      <span className="muted">
        {info.note} The open document ({doc?.snapshot.name ?? 'Untitled'}) stays as it is.
      </span>
    </DialogFrame>
  )
}
