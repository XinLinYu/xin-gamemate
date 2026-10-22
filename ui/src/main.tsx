import { createRoot } from 'react-dom/client';
import { Component } from 'react';
import type { ReactNode } from 'react';
import { App } from './App';
import { callHost } from './host';
import './styles.css';

class AppBoundary extends Component<{ children: ReactNode }, { failed: boolean; error: string }> {
  state = { failed: false, error: '' };
  static getDerivedStateFromError() { return { failed: true }; }
  render() {
    if (this.state.failed) {
      return <main className="fatal-error" role="alert"><h1>界面暂时无法显示</h1><p>请重新加载界面，或退出软件后重新打开。</p>{this.state.error && <p>{this.state.error}</p>}<button className="secondary-button" onClick={() => location.reload()}>重新加载</button><button className="secondary-button" onClick={() => { void callHost('app.quit').catch(reason => this.setState({ error: reason instanceof Error ? reason.message : '退出未能完成，请重新加载后重试。' })); }}>退出软件</button></main>;
    }
    return this.props.children;
  }
}

createRoot(document.getElementById('root')!).render(<AppBoundary><App /></AppBoundary>);
