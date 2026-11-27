import type { ReactNode } from 'react';
import type { AiSourceCitation } from './host';

function isSafeHttpUrl(url: string): boolean {
  return /^https?:\/\/[^\s<>]+$/i.test(url.trim());
}

function renderInline(
  text: string,
  verifiedUrls: ReadonlySet<string>,
  onOpenVerifiedLink?: (url: string) => void,
  keyPrefix = 'i',
): ReactNode[] {
  const nodes: ReactNode[] = [];
  // Matches: `code`, [label](url with optional balanced parens), **bold**, *italic*
  const pattern = /`([^`\n]+)`|\[([^\]\n]+)\]\(((?:[^()\s]+|\([^()\s]*\))+)\)|\*\*([^*\n]+)\*\*|\*([^*\n]+)\*/g;
  let lastIndex = 0;
  let match: RegExpExecArray | null;
  let part = 0;

  while ((match = pattern.exec(text)) !== null) {
    if (match.index > lastIndex) {
      nodes.push(text.slice(lastIndex, match.index));
    }
    const key = `${keyPrefix}-${part++}`;
    if (match[1] !== undefined) {
      nodes.push(<code key={key}>{match[1]}</code>);
    } else if (match[2] !== undefined && match[3] !== undefined) {
      const label = match[2];
      const url = match[3].trim();
      if (isSafeHttpUrl(url) && verifiedUrls.has(url) && onOpenVerifiedLink) {
        nodes.push(
          <button
            key={key}
            type="button"
            className="md-verified-link"
            title={url}
            onClick={() => onOpenVerifiedLink(url)}
          >
            {label}
          </button>,
        );
      } else {
        // Never allow unverified or non-HTTP(S) links to become clickable.
        nodes.push(<span key={key} className="md-plain-link">{label}</span>);
      }
    } else if (match[4] !== undefined) {
      nodes.push(<strong key={key}>{match[4]}</strong>);
    } else if (match[5] !== undefined) {
      nodes.push(<em key={key}>{match[5]}</em>);
    }
    lastIndex = pattern.lastIndex;
  }

  if (lastIndex < text.length) {
    nodes.push(text.slice(lastIndex));
  }
  return nodes;
}

function splitTableCells(line: string): string[] {
  let trimmed = line.trim();
  if (trimmed.startsWith('|')) trimmed = trimmed.slice(1);
  if (trimmed.endsWith('|')) trimmed = trimmed.slice(0, -1);
  return trimmed.split('|').map(cell => cell.trim());
}

function isTableSeparator(line: string): boolean {
  const trimmed = line.trim();
  if (!trimmed.includes('-')) return false;
  return /^\|?(\s*:?-{3,}:?\s*\|)+\s*:?-{3,}:?\s*\|?$/.test(trimmed);
}

export function SafeMarkdown({
  content,
  sources,
  onOpenVerifiedLink,
}: {
  content: string;
  sources: AiSourceCitation[];
  onOpenVerifiedLink?: (url: string) => void;
}) {
  const verifiedUrls = new Set(sources.map(source => source.url.trim()).filter(isSafeHttpUrl));
  const lines = content.replace(/\r\n?/g, '\n').split('\n');
  const blocks: ReactNode[] = [];
  let i = 0;

  while (i < lines.length) {
    const line = lines[i];
    const trimmed = line.trim();

    if (!trimmed) {
      i++;
      continue;
    }

    // Fenced code block
    if (trimmed.startsWith('```')) {
      const lang = trimmed.slice(3).trim();
      const codeLines: string[] = [];
      i++;
      while (i < lines.length && !lines[i].trim().startsWith('```')) {
        codeLines.push(lines[i]);
        i++;
      }
      if (i < lines.length) i++;
      blocks.push(
        <pre key={`code-${i}`} className="md-code-block" data-lang={lang || undefined}>
          <code>{codeLines.join('\n')}</code>
        </pre>,
      );
      continue;
    }

    // Heading (# .. ####)
    const heading = /^(#{1,4})\s+(.+)$/.exec(trimmed);
    if (heading) {
      const level = heading[1].length;
      const headingContent = renderInline(heading[2], verifiedUrls, onOpenVerifiedLink, `h-${i}`);
      if (level === 1) blocks.push(<h3 key={`h-${i}`} className="md-h1">{headingContent}</h3>);
      else if (level === 2) blocks.push(<h4 key={`h-${i}`} className="md-h2">{headingContent}</h4>);
      else blocks.push(<h5 key={`h-${i}`} className="md-h3">{headingContent}</h5>);
      i++;
      continue;
    }

    // Horizontal rule
    if (/^(-{3,}|\*{3,}|_{3,})$/.test(trimmed)) {
      blocks.push(<hr key={`hr-${i}`} className="md-hr" />);
      i++;
      continue;
    }

    // Pipe table
    if (trimmed.includes('|') && i + 1 < lines.length && isTableSeparator(lines[i + 1])) {
      const headers = splitTableCells(line);
      const startLine = i;
      i += 2;
      const rows: string[][] = [];
      while (i < lines.length && lines[i].trim() && lines[i].includes('|')) {
        rows.push(splitTableCells(lines[i]));
        i++;
      }
      blocks.push(
        <div key={`tbl-${startLine}`} className="md-table-wrap">
          <table className="md-table">
            <thead>
              <tr>
                {headers.map((cell, cIdx) => (
                  <th key={cIdx}>{renderInline(cell, verifiedUrls, onOpenVerifiedLink, `th-${startLine}-${cIdx}`)}</th>
                ))}
              </tr>
            </thead>
            <tbody>
              {rows.map((row, rIdx) => (
                <tr key={rIdx}>
                  {headers.map((_, cIdx) => (
                    <td key={cIdx}>{renderInline(row[cIdx] ?? '', verifiedUrls, onOpenVerifiedLink, `td-${startLine}-${rIdx}-${cIdx}`)}</td>
                  ))}
                </tr>
              ))}
            </tbody>
          </table>
        </div>,
      );
      continue;
    }

    // Blockquote
    if (trimmed.startsWith('>')) {
      const quoteLines: string[] = [];
      const startLine = i;
      while (i < lines.length && lines[i].trim().startsWith('>')) {
        quoteLines.push(lines[i].trim().replace(/^>\s?/, ''));
        i++;
      }
      blocks.push(
        <blockquote key={`bq-${startLine}`} className="md-quote">
          {quoteLines.map((qLine, qIdx) => (
            <p key={qIdx}>{renderInline(qLine, verifiedUrls, onOpenVerifiedLink, `bq-${startLine}-${qIdx}`)}</p>
          ))}
        </blockquote>,
      );
      continue;
    }

    // Unordered list
    if (/^[-*+]\s+/.test(trimmed)) {
      const items: string[] = [];
      const startLine = i;
      while (i < lines.length && /^[-*+]\s+/.test(lines[i].trim())) {
        items.push(lines[i].trim().replace(/^[-*+]\s+/, ''));
        i++;
      }
      blocks.push(
        <ul key={`ul-${startLine}`} className="md-list">
          {items.map((item, idx) => (
            <li key={idx}>{renderInline(item, verifiedUrls, onOpenVerifiedLink, `ul-${startLine}-${idx}`)}</li>
          ))}
        </ul>,
      );
      continue;
    }

    // Ordered list
    if (/^\d+\.\s+/.test(trimmed)) {
      const items: string[] = [];
      const startLine = i;
      while (i < lines.length && /^\d+\.\s+/.test(lines[i].trim())) {
        items.push(lines[i].trim().replace(/^\d+\.\s+/, ''));
        i++;
      }
      blocks.push(
        <ol key={`ol-${startLine}`} className="md-list">
          {items.map((item, idx) => (
            <li key={idx}>{renderInline(item, verifiedUrls, onOpenVerifiedLink, `ol-${startLine}-${idx}`)}</li>
          ))}
        </ol>,
      );
      continue;
    }

    // Paragraph (coalesce consecutive non-block lines)
    const paraLines: string[] = [];
    const startLine = i;
    while (
      i < lines.length &&
      lines[i].trim() &&
      !lines[i].trim().startsWith('```') &&
      !/^(#{1,4})\s+/.test(lines[i].trim()) &&
      !lines[i].trim().startsWith('>') &&
      !/^[-*+]\s+/.test(lines[i].trim()) &&
      !/^\d+\.\s+/.test(lines[i].trim()) &&
      !(lines[i].includes('|') && i + 1 < lines.length && isTableSeparator(lines[i + 1]))
    ) {
      paraLines.push(lines[i]);
      i++;
    }
    blocks.push(
      <p key={`p-${startLine}`} className="md-paragraph">
        {paraLines.map((pLine, pIdx) => (
          <span key={pIdx}>
            {pIdx > 0 && <br />}
            {renderInline(pLine, verifiedUrls, onOpenVerifiedLink, `p-${startLine}-${pIdx}`)}
          </span>
        ))}
      </p>,
    );
  }

  return <div className="md-body">{blocks}</div>;
}
