import { characterStyles, deleteTextStyle, applyTextStyle, newTextStyle, paragraphStyles, type CharacterStyle } from '../../actions/index.ts'
import { type ParagraphStyle } from '../../actions/index.ts'
import { store, useApp } from '../../state/store.ts'
import { Icon, Panel } from '../widgets/widgets.tsx'

function StyleList({ kind }: { kind: 'character' | 'paragraph' }) {
  useApp((s) => s.textStylesVersion)
  const active = useApp((s) => s.activeTextStyle[kind])
  const styles: readonly (CharacterStyle | ParagraphStyle)[] = kind === 'character' ? characterStyles() : paragraphStyles()
  const chosen = styles.find((s) => s.name === active)
  return (
    <div className="text-styles-page">
      <div className="tool-preset-list panel-list" role="listbox" aria-label={kind === 'character' ? 'Character styles' : 'Paragraph styles'}>
        {styles.map((s) => {
          const c = s as CharacterStyle
          const p = s as ParagraphStyle
          return (
            <div key={s.name} role="option" aria-selected={s.name === active} className={s.name === active ? 'tool-preset-row active' : 'tool-preset-row'} onClick={() => applyTextStyle(s, kind)}>
              {kind === 'character' ? (
                <span className="text-style-sample" style={{ font: `${c.font?.startsWith('bold') ? '700 ' : ''}${c.font?.includes('italic') ? 'italic ' : ''}15px ${c.font?.replace(/^(bold |italic |bold italic )/, '') ?? 'inherit'}`, color: c.color ? `rgb(${c.color.join(',')})` : undefined }}>
                  Aa
                </span>
              ) : (
                <Icon name={p.justify ? 'alignJustify' : p.align === 'center' ? 'alignCenter' : p.align === 'right' ? 'alignRight' : 'alignLeft'} size={14} />
              )}
              <span className="tool-preset-name">{s.name}</span>
              {kind === 'character' && c.size ? <span className="muted">{c.size} px</span> : null}
            </div>
          )
        })}
      </div>
      <footer className="panel-footer">
        <span className="grow" />
        <button
          title={`Create new ${kind} style from the selected type`}
          aria-label={`Create new ${kind} style`}
          onClick={() => {
            const name = newTextStyle(kind)
            if (name) store.set((s) => ({ activeTextStyle: { ...s.activeTextStyle, [kind]: name } }))
          }}
        >
          <Icon name="plus" size={14} />
        </button>
        <button title="Delete style" aria-label={`Delete ${kind} style`} disabled={!chosen?.user} onClick={() => chosen && deleteTextStyle(kind, chosen.name)}>
          <Icon name="trash" size={14} />
        </button>
      </footer>
    </div>
  )
}

export function TextStylesPanel() {
  return <Panel id="textStyles" tabs={['Character Styles', 'Paragraph Styles']} pages={[<StyleList key="c" kind="character" />, <StyleList key="p" kind="paragraph" />]} />
}
