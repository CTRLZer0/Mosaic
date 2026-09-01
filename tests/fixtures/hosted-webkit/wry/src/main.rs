// Mosaic — physical-device Hosted WebKit Wry smoke fixture.
// SPDX-License-Identifier: AGPL-3.0-only

use std::io::{self, Write};

use tao::{
    dpi::LogicalSize,
    event::{Event, WindowEvent},
    event_loop::{ControlFlow, EventLoop},
    window::WindowBuilder,
};
use wry::{http::Request, WebViewBuilder};

const HTML: &str = r#"<!doctype html>
<html>
<head>
  <meta name="viewport" content="width=device-width">
  <style>
    body { margin: 0; height: 100vh; display: grid; place-items: center;
           color: white; background: #241542; font: 28px -apple-system; }
    main { padding: 48px; border-radius: 28px; background: #7449c6;
           box-shadow: 0 24px 80px #0008; }
    small { display: block; margin-top: 18px; color: #eadfff; }
  </style>
</head>
<body>
  <main>Wry on Mosaic Hosted WebKit<small id="status">waiting for IPC</small></main>
  <script>
    addEventListener('DOMContentLoaded', () => {
      document.getElementById('status').textContent = 'JavaScript → Rust IPC ready';
      window.ipc.postMessage('mosaic-hosted-webkit-ready');
    });
  </script>
</body>
</html>"#;

fn main() -> wry::Result<()> {
    let event_loop = EventLoop::new();
    let window = WindowBuilder::new()
        .with_title("Mosaic Hosted WebKit Wry Smoke")
        .with_inner_size(LogicalSize::new(820.0, 520.0))
        .build(&event_loop)
        .expect("create Tao window");

    let webview = WebViewBuilder::new()
        .with_html(HTML)
        .with_ipc_handler(|request: Request<String>| {
            if request.body() == "mosaic-hosted-webkit-ready" {
                println!("HOSTED_WEBKIT_SMOKE_READY wry");
                let _ = io::stdout().flush();
            }
        })
        .build(&window)?;

    event_loop.run(move |event, _, control_flow| {
        let _keep_webview_alive = &webview;
        *control_flow = ControlFlow::Wait;
        if let Event::WindowEvent {
            event: WindowEvent::CloseRequested,
            ..
        } = event
        {
            *control_flow = ControlFlow::Exit;
        }
    });
}
