.class public Lcom/chii/cloudmart/MainActivity;
.super Landroid/app/Activity;
.source "MainActivity.smali"

# 单字段: 当前 WebView(用于返回键回退)
.field private mWebView:Landroid/webkit/WebView;


.method public constructor <init>()V
    .locals 0
    invoke-direct {p0}, Landroid/app/Activity;-><init>()V
    return-void
.end method


.method protected onCreate(Landroid/os/Bundle;)V
    .locals 3

    invoke-super {p0, p1}, Landroid/app/Activity;->onCreate(Landroid/os/Bundle;)V

    # 建 WebView 并开启 JS / DOM 存储(页面自身无需任何本地代码)
    new-instance v0, Landroid/webkit/WebView;
    invoke-direct {v0, p0}, Landroid/webkit/WebView;-><init>(Landroid/content/Context;)V
    iput-object v0, p0, Lcom/chii/cloudmart/MainActivity;->mWebView:Landroid/webkit/WebView;

    invoke-virtual {v0}, Landroid/webkit/WebView;->getSettings()Landroid/webkit/WebSettings;
    move-result-object v1

    const/4 v2, 0x1
    invoke-virtual {v1, v2}, Landroid/webkit/WebSettings;->setJavaScriptEnabled(Z)V
    invoke-virtual {v1, v2}, Landroid/webkit/WebSettings;->setDomStorageEnabled(Z)V

    # 全屏铺满并加载系统首页
    invoke-virtual {p0, v0}, Landroid/app/Activity;->setContentView(Landroid/view/View;)V
    const-string v1, "https://inventory.example.com/system/"
    invoke-virtual {v0, v1}, Landroid/webkit/WebView;->loadUrl(Ljava/lang/String;)V

    return-void
.end method


.method public onBackPressed()V
    .locals 2

    # WebView 可回退则回退, 否则交给系统默认(退出)
    iget-object v0, p0, Lcom/chii/cloudmart/MainActivity;->mWebView:Landroid/webkit/WebView;
    if-eqz v0, :cond_default

    invoke-virtual {v0}, Landroid/webkit/WebView;->canGoBack()Z
    move-result v1
    if-eqz v1, :cond_default

    invoke-virtual {v0}, Landroid/webkit/WebView;->goBack()V
    return-void

    :cond_default
    invoke-super {p0}, Landroid/app/Activity;->onBackPressed()V
    return-void
.end method
