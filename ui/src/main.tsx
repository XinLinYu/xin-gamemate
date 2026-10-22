import { createRoot } from 'react-dom/client';
import { Component } from 'react';
import type { ReactNode } from 'react';
import { App } from './App';
import './styles.css';

class AppBoundary extends Component<{ children: ReactNode }, { failed: boolean }> {
  state = { failed: false };
  static getDerivedStateFromError() { return { failed: true }; }
  render() {
    if (this.state.failed) {
      return <main className="fatal-error" role="alert"><h1>界面暂时无法显示</h1><p>请重新加载界面，或从标题栏退出后再打开。</p><button onClick={() => location.reload()}>重新加载</button></main>;
    }
    return this.props.children;
  }
}

createRoot(document.getElementById('root')!).render(<AppBoundary><App /></AppBoundary>);
