import { createRoot } from 'react-dom/client';
import { Component } from 'react';
import type { ReactNode } from 'react';
import { App } from './App';
import { callHost } from './host';
import appLogo from './assets/xingamemate-icon.png';
import './styles.css';

class AppBoundary extends Component<{ children: ReactNode }, { failed: boolean; error: string }> {
  state = { failed: false, error: '' };
  static getDerivedStateFromError() { return { failed: true }; }
  render() {
    if (this.state.failed) {
      return <main className="fatal-error" role="alert">
        <img src={appLogo} width={48} height={48} alt="" />
        <h1>界面暂时无法显示</h1>
        <p>请重新加载界面，或退出应用后重新打开。</p>
        {this.state.error && <p>{this.state.error}</p>}
        <div className="fatal-error-actions">
          <button type="button" className="primary-button" onClick={() => location.reload()}>重新加载</button>
          <button type="button" className="secondary-button" onClick={() => { void callHost('app.quit').catch(reason => this.setState({ error: reason instanceof Error ? reason.message : '退出未能完成，请重试。' })); }}>退出应用</button>
        </div>
      </main>;
    }
    return this.props.children;
  }
}

createRoot(document.getElementById('root')!).render(<AppBoundary><App /></AppBoundary>);
