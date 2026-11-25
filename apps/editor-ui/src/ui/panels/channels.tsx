import { duotoneTypeName } from '../../model/duotone.ts'
import { useEffect, useState } from 'react'
import * as actions from '../../actions/index.ts'
import { useDoc, type SelectionMode } from '../../state/store.ts'
import type { ColorChannel, Thumb } from '../../session/session.ts'
import { Icon } from '../widgets/widgets.tsx'
import { LayerThumb } from './thumb.tsx'

export function ChannelsPage() {
  const doc = useDoc()
  const [editing, setEditing] = useState<string | null>(null)
  const revision = doc?.snapshot.revision
  useEffect(() => {
    doc?.requestChannelThumbs()
  }, [doc, revision])
  if (!doc) return <div className="empty">No document</div>
  const alphas = doc.channels.filter((c) => !c.quick_mask)
  const quick = doc.quickMask
  const chosen = alphas.find((c) => c.id === doc.channelTarget) ?? null
  const colors = doc.colorThumbs
  const solo = doc.channelSolo
  const single = doc.colorChannel
  const color = (key: ColorChannel | null, name: string, keys: string, thumb: Thumb | undefined) => {
    const active = !chosen && !quick && (single ? key === single : true)
    const shown = !solo || (key !== null && single === key)
    return (
      <div key={key ?? 'composite'} className={active ? 'channel-row active' : 'channel-row'} onPointerDown={() => doc.setChannelTarget(key)}>
        <span
          className={shown ? 'layer-eye' : 'layer-eye off'}
          role="checkbox"
          aria-checked={shown}
          aria-label={`Show ${name}`}
          onPointerDown={(e) => {
            if (!chosen && !single) return
            e.stopPropagation()
            doc.setChannelSolo(!solo)
          }}
        >
          <Icon name="eye" size={14} />
        </span>
        <span className="channel-thumb">
          <LayerThumb thumb={thumb} />
        </span>
        <span className="channel-name">{name}</span>
        <span className="channel-keys">{keys}</span>
      </div>
    )
  }
  const mode = (e: { shiftKey: boolean; altKey: boolean }): SelectionMode => (e.shiftKey && e.altKey ? 'intersect' : e.shiftKey ? 'add' : e.altKey ? 'subtract' : 'replace')
  return (
    <>
      <div className="channels-list">
        {doc.snapshot.color_mode && doc.snapshot.color_mode !== 'rgb' ? (
          color(null, doc.snapshot.color_mode === 'gray' ? 'Gray' : doc.snapshot.color_mode === 'indexed' ? 'Index' : doc.snapshot.color_mode === 'bitmap' ? 'Bitmap' : duotoneTypeName(doc.snapshot.duotone?.inks.length ?? 1), '⌘2', colors?.rgb)
        ) : (
          <>
            {color(null, 'RGB', '⌘2', colors?.rgb)}
            {color('red', 'Red', '⌘3', colors?.r)}
            {color('green', 'Green', '⌘4', colors?.g)}
            {color('blue', 'Blue', '⌘5', colors?.b)}
          </>
        )}
        {alphas.map((ch, i) => (
          <div
            key={ch.id}
            data-channel={ch.id}
            className={['channel-row', chosen?.id === ch.id ? 'active' : ''].join(' ')}
            onPointerDown={(e) => {
              if (e.metaKey) {
                actions.loadSelection(ch.id, mode(e))
                return
              }
              doc.setChannelTarget(ch.id)
            }}
            onDoubleClick={() => setEditing(ch.id)}
          >
            <span className={chosen?.id === ch.id ? 'layer-eye' : 'layer-eye off'}>
              <Icon name="eye" size={14} />
            </span>
            <span className="channel-thumb" title="Cmd-click: load the channel as a selection · double-click: Channel Options" onDoubleClick={(e) => (e.stopPropagation(), actions.openChannelOptions(ch.id))}>
              <LayerThumb thumb={doc.channelThumbs.get(ch.id)} />
            </span>
            {editing === ch.id ? (
              <input
                className="layer-name-input"
                defaultValue={ch.name}
                autoFocus
                onKeyDown={(e) => {
                  if (e.key === 'Enter') {
                    actions.renameChannel(ch.id, (e.target as HTMLInputElement).value.trim())
                    setEditing(null)
                  }
                  if (e.key === 'Escape') setEditing(null)
                  e.stopPropagation()
                }}
                onBlur={(e) => {
                  actions.renameChannel(ch.id, e.target.value.trim())
                  setEditing(null)
                }}
              />
            ) : (
              <span className="channel-name">{ch.name}</span>
            )}
            <span className="channel-keys">{i < 4 ? `⌘${i + 6}` : ''}</span>
          </div>
        ))}
        {quick ? (
          <div key={quick.id} className="channel-row quick active" data-channel={quick.id} onDoubleClick={() => actions.openChannelOptions(quick.id)}>
            <span className="layer-eye">
              <Icon name="eye" size={14} />
            </span>
            <span className="channel-thumb">
              <LayerThumb thumb={doc.channelThumbs.get(quick.id)} />
            </span>
            <span className="channel-name">Quick Mask</span>
          </div>
        ) : null}
      </div>
      <footer className="channels-footer">
        <span className={chosen ? '' : 'disabled'} title="Load channel as selection" onClick={(e) => chosen && actions.loadSelection(chosen.id, mode(e))}>
          <span className="load-channel-icon" />
        </span>
        <span className={doc.selection && !quick ? '' : 'disabled'} title="Save selection as channel" onClick={() => doc.selection && !quick && actions.saveSelection({ name: '' })}>
          <Icon name="mask" size={15} />
        </span>
        <span
          className={quick ? 'disabled' : ''}
          role="button"
          aria-label="Create new channel"
          title="Create new channel (⌥-click: duplicate the current channel)"
          onClick={(e) => {
            if (quick) return
            if (e.altKey && chosen) actions.duplicateChannel(chosen.id)
            else actions.newChannel()
          }}
        >
          <Icon name="plus" size={15} />
        </span>
        <span
          className={chosen ? '' : 'disabled'}
          title="Delete current channel"
          onClick={() => {
            if (!chosen) return
            actions.deleteChannel(chosen.id)
            doc.setChannelTarget(null)
          }}
        >
          <Icon name="trash" size={15} />
        </span>
      </footer>
    </>
  )
}
