package local.yoradio.remote;

import android.Manifest;
import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.net.Uri;
import android.net.wifi.WifiNetworkSpecifier;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.view.Gravity;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.provider.Settings;
import android.text.InputType;
import android.util.TypedValue;
import android.view.View;
import android.webkit.*;
import android.widget.*;
import java.net.URI;

public class MainActivity extends Activity {
    private static final String SETUP_SSID = "yoRadioAP";
    private static final String SETUP_PASSWORD = "12345987";
    private static final String SETUP_URL = "http://192.168.4.1/";
    private static final String START_MESSAGE =
            "Tap Wi-Fi Setup for a new radio, or Address to connect to a configured radio.";
    private static final int SETUP_PERMISSION = 2;
    private static final int WIFI_SETTINGS = 3;

    private WebView web;
    private String address;
    private ConnectivityManager connectivity;
    private ConnectivityManager.NetworkCallback setupRequest;
    private Network setupNetwork;
    private boolean setupMode;
    private LinearLayout connectionStatus;
    private TextView connectionMessage;
    private Button retry;
    private boolean loading;
    private final Runnable timeout = () -> {
        if (loading) connectionFailed();
    };
    private ValueCallback<Uri[]> files;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        address = getPreferences(MODE_PRIVATE).getString("address", "");
        connectivity = getSystemService(ConnectivityManager.class);
        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        LinearLayout toolbar = new LinearLayout(this);
        toolbar.addView(button("Address", 34, () -> chooseAddress()));
        toolbar.addView(button("Reload", 34, this::reload));
        toolbar.addView(button("Wi-Fi Setup", 34, this::startSetup));
        layout.setBackgroundColor(0xff010101);
        toolbar.setPadding(dp(12), dp(8), dp(12), dp(5));
        layout.addView(toolbar, new LinearLayout.LayoutParams(-1, -2));
        connectionStatus = new LinearLayout(this);
        connectionStatus.setOrientation(LinearLayout.VERTICAL);
        connectionStatus.setPadding(dp(16), dp(12), dp(16), dp(12));
        connectionMessage = new TextView(this);
        connectionStatus.addView(connectionMessage);
        LinearLayout retryRow = new LinearLayout(this);
        retry = button("Retry", this::reload);
        retryRow.addView(retry);
        connectionStatus.addView(retryRow);
        layout.addView(connectionStatus);
        connectionStatus.setVisibility(View.GONE);
        web = new WebView(this);
        web.setBackgroundColor(0xff010101);
        web.getSettings().setJavaScriptEnabled(true);
        web.getSettings().setDomStorageEnabled(true);
        web.getSettings().setUseWideViewPort(true);
        web.getSettings().setAllowFileAccess(false);
        web.setDownloadListener((url, agent, disposition, mime, length) -> openExternal(url));
        web.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView view, WebResourceRequest request) {
                if (!request.isForMainFrame()) return false;
                Uri url = request.getUrl();
                Uri radio = Uri.parse(setupMode ? SETUP_URL : address);
                if (radio.getHost() != null && radio.getHost().equalsIgnoreCase(url.getHost())
                        && radio.getPort() == url.getPort() && radio.getScheme().equals(url.getScheme())) return false;
                openExternal(url.toString());
                return true;
            }
            @Override public void onPageFinished(WebView view, String url) {
                view.evaluateJavascript("(function(){"
                    + "if(document.getElementById('yoradio-android-spacing'))return;"
                    + "var style=document.createElement('style');"
                    + "style.id='yoradio-android-spacing';"
                    + "style.textContent='#content.idx,#content.idx #playerwrap{padding-top:0!important}';"
                    + "document.head.appendChild(style);"
                    + "})()", null);
            }

            @Override public void onPageCommitVisible(WebView view, String url) {
                if (!loading) return;
                loading = false;
                web.removeCallbacks(timeout);
                connectionStatus.setVisibility(View.GONE);
            }
            @Override public void onReceivedHttpError(WebView view, WebResourceRequest request,
                    WebResourceResponse response) {
                if (request.isForMainFrame()) connectionFailed();
            }
            @Override public void onReceivedError(WebView view, WebResourceRequest request, WebResourceError failure) {
                if (request.isForMainFrame()) connectionFailed();
            }
        });
        web.setWebChromeClient(new WebChromeClient() {
            @Override public boolean onShowFileChooser(WebView view, ValueCallback<Uri[]> callback,
                    FileChooserParams params) {
                if (files != null) files.onReceiveValue(null);
                files = callback;
                try { startActivityForResult(params.createIntent(), 1); }
                catch (RuntimeException unavailable) { files = null; callback.onReceiveValue(null); }
                return true;
            }
        });
        layout.addView(web, new LinearLayout.LayoutParams(-1, 0, 1));
        setContentView(layout);
        if (address.isEmpty()) showHome();
        else connect();
    }

    private void startSetup() {
        leaveSetup();
        setupMode = true;
        loading = false;
        web.removeCallbacks(timeout);
        web.stopLoading();
        web.setVisibility(View.INVISIBLE);
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) {
            showManualSetup("Join the radio's setup network in Android Wi-Fi settings.");
            return;
        }
        String permission = Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                ? Manifest.permission.NEARBY_WIFI_DEVICES : Manifest.permission.ACCESS_FINE_LOCATION;
        if (checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED) {
            requestSetupNetwork();
        } else {
            showStatus("Allow Wi-Fi access to connect to " + SETUP_SSID + ".", false);
            String[] permissions = Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                    ? new String[]{permission}
                    : new String[]{Manifest.permission.ACCESS_COARSE_LOCATION, permission};
            requestPermissions(permissions, SETUP_PERMISSION);
        }
    }

    @Override public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(requestCode, permissions, results);
        if (requestCode != SETUP_PERMISSION || !setupMode) return;
        String permission = Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU
                ? Manifest.permission.NEARBY_WIFI_DEVICES : Manifest.permission.ACCESS_FINE_LOCATION;
        if (checkSelfPermission(permission) == PackageManager.PERMISSION_GRANTED) requestSetupNetwork();
        else showManualSetup("Android did not grant Wi-Fi access for automatic setup.");
    }

    private void requestSetupNetwork() {
        showStatus("Connecting to " + SETUP_SSID + ". Confirm the connection if Android asks.", false);
        WifiNetworkSpecifier specifier = new WifiNetworkSpecifier.Builder()
                .setSsid(SETUP_SSID)
                .setWpa2Passphrase(SETUP_PASSWORD)
                .build();
        NetworkRequest request = new NetworkRequest.Builder()
                .addTransportType(NetworkCapabilities.TRANSPORT_WIFI)
                .removeCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET)
                .setNetworkSpecifier(specifier)
                .build();
        setupRequest = new ConnectivityManager.NetworkCallback() {
            @Override public void onAvailable(Network network) {
                if (setupRequest != this) return;
                if (!connectivity.bindProcessToNetwork(network)) {
                    showManualSetup("Android could not route traffic to " + SETUP_SSID + ".");
                    return;
                }
                setupNetwork = network;
                loadPage(SETUP_URL, "Opening yoRadio Wi-Fi setup...");
            }

            @Override public void onUnavailable() {
                if (setupRequest != this) return;
                setupRequest = null;
                showManualSetup("Could not join " + SETUP_SSID + ". Check that Wi-Fi is on and the radio is in setup mode.");
            }

            @Override public void onLost(Network network) {
                if (setupRequest != this || !network.equals(setupNetwork)) return;
                releaseSetupNetwork();
                loading = false;
                web.removeCallbacks(timeout);
                showStatus("The setup network disconnected. If you saved your Wi-Fi details, wait for the radio to restart, then tap Address.", true);
            }
        };
        try {
            connectivity.requestNetwork(request, setupRequest, new Handler(getMainLooper()), 45000);
        } catch (IllegalArgumentException | SecurityException unavailable) {
            setupRequest = null;
            showManualSetup("Automatic connection is unavailable. Check that Android Wi-Fi is on.");
        }
    }

    private void showManualSetup(String message) {
        releaseSetupNetwork();
        showStatus(message, true);
        new AlertDialog.Builder(this)
                .setTitle("Connect to " + SETUP_SSID)
                .setMessage(message + "\n\nNetwork: " + SETUP_SSID + "\nPassword: " + SETUP_PASSWORD
                        + "\n\nIf Android reports no internet, choose to stay connected. Return here and tap Open setup.")
                .setNegativeButton("Cancel", null)
                .setNeutralButton("Wi-Fi settings", (dialog, button) ->
                        startActivityForResult(new Intent(Settings.ACTION_WIFI_SETTINGS), WIFI_SETTINGS))
                .setPositiveButton("Open setup", (dialog, button) -> loadPage(SETUP_URL, "Opening yoRadio Wi-Fi setup..."))
                .show();
    }

    private void releaseSetupNetwork() {
        if (setupNetwork != null) {
            connectivity.bindProcessToNetwork(null);
            setupNetwork = null;
        }
        if (setupRequest != null) {
            connectivity.unregisterNetworkCallback(setupRequest);
            setupRequest = null;
        }
    }

    private void leaveSetup() {
        releaseSetupNetwork();
        setupMode = false;
    }

    private void reload() {
        if (!setupMode) connect();
        else if (setupNetwork != null) loadPage(SETUP_URL, "Opening yoRadio Wi-Fi setup...");
        else startSetup();
    }

    private void connect() {
        leaveSetup();
        if (address.isEmpty()) {
            showHome();
            chooseAddress();
            return;
        }
        loadPage(address, "Connecting to yoRadio...");
    }

    private void showHome() {
        web.setVisibility(View.INVISIBLE);
        showStatus(START_MESSAGE, false);
    }

    private void loadPage(String url, String message) {
        web.removeCallbacks(timeout);
        web.stopLoading();
        web.setVisibility(View.VISIBLE);
        loading = true;
        showStatus(message, false);
        web.postDelayed(timeout, 10000);
        web.loadUrl(url);
    }

    private void connectionFailed() {
        loading = false;
        web.removeCallbacks(timeout);
        web.stopLoading();
        showStatus(setupMode ? "Could not open Wi-Fi setup. Check that the radio is still in setup mode."
                : "Could not reach yoRadio. Check Wi-Fi and that the radio is on.", true);
    }

    private void showStatus(String message, boolean allowRetry) {
        connectionMessage.setText(message);
        retry.setVisibility(allowRetry ? View.VISIBLE : View.GONE);
        connectionStatus.setVisibility(View.VISIBLE);
    }

    @Override protected void onDestroy() {
        leaveSetup();
        web.removeCallbacks(timeout);
        super.onDestroy();
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    private Button button(String text, Runnable action) { return button(text, 48, action); }

    private Button button(String text, int height, Runnable action) {
        int teal = 0xff25d4c3;
        GradientDrawable shape = new GradientDrawable();
        shape.setColor(0xff272727);
        shape.setStroke(dp(1), teal);
        shape.setCornerRadius(dp(24));

        Button button = new Button(this) {
            private final android.graphics.Rect labelBounds = new android.graphics.Rect();

            @Override protected void onDraw(android.graphics.Canvas canvas) {
                String label = getText().toString();
                getPaint().getTextBounds(label, 0, label.length(), labelBounds);
                float center = getBaseline() + labelBounds.exactCenterY();
                int saved = canvas.save();
                canvas.translate(0, getHeight() / 2f - center);
                super.onDraw(canvas);
                canvas.restoreToCount(saved);
            }
        };
        button.setText(text);
        button.setAllCaps(false);
        button.setTextColor(teal);
        button.setTextSize(16);
        button.setGravity(Gravity.CENTER);
        button.setPadding(dp(8), 0, dp(8), 0);
        button.setMaxLines(1);
        button.setAutoSizeTextTypeUniformWithConfiguration(12, 16, 1, TypedValue.COMPLEX_UNIT_SP);
        button.setStateListAnimator(null);
        button.setBackground(new RippleDrawable(ColorStateList.valueOf(0x3325d4c3), shape, null));
        Typeface font = Typeface.createFromAsset(getAssets(), "le-roman.ttf");
        button.setTypeface(font);
        LinearLayout.LayoutParams size = new LinearLayout.LayoutParams(0, dp(height), 1f);
        size.setMargins(dp(4), 0, dp(4), 0);
        button.setLayoutParams(size);
        button.setOnClickListener(v -> action.run());
        return button;
    }

    private void chooseAddress() {
        EditText input = new EditText(this);
        input.setSingleLine(true);
        input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        input.setHint("Radio IP address or local URL");
        input.setText(address);
        Typeface font = Typeface.createFromAsset(getAssets(), "le-roman.ttf");
        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(dp(16), dp(16), dp(16), dp(12));
        GradientDrawable background = new GradientDrawable();
        background.setColor(0xff010101);
        background.setCornerRadius(dp(16));
        background.setStroke(dp(1), 0xff25d4c3);
        panel.setBackground(background);
        TextView title = new TextView(this);
        title.setText("yoRadio address");
        title.setTextColor(0xff25d4c3);
        title.setTextSize(20);
        title.setTypeface(font);
        title.setGravity(Gravity.CENTER);
        panel.addView(title);
        input.setTypeface(font);
        input.setTextColor(0xffffffff);
        input.setHintTextColor(0xffb0b0b0);
        input.setBackgroundTintList(ColorStateList.valueOf(0xff25d4c3));
        panel.addView(input, new LinearLayout.LayoutParams(-1, dp(56)));
        AlertDialog dialog = new AlertDialog.Builder(this).setView(panel).create();
        LinearLayout actions = new LinearLayout(this);
        actions.addView(button("Cancel", dialog::dismiss));
        actions.addView(button("Connect", () -> {
            String value = input.getText().toString().trim();
            if (!value.contains("://")) value = "http://" + value;
            try {
                URI uri = URI.create(value);
                if (uri.getHost() == null || uri.getRawUserInfo() != null || uri.getPort() > 65535
                        || !("http".equalsIgnoreCase(uri.getScheme()) || "https".equalsIgnoreCase(uri.getScheme())))
                    throw new IllegalArgumentException();
                address = value;
                getPreferences(MODE_PRIVATE).edit().putString("address", address).apply();
                connect();
                dialog.dismiss();
            } catch (IllegalArgumentException invalid) {
                input.setError("Enter a valid IP address or HTTP(S) URL");
            }
        }));
        panel.addView(actions);
        dialog.show();
        if (dialog.getWindow() != null)
            dialog.getWindow().setBackgroundDrawableResource(android.R.color.transparent);
    }

    private void openExternal(String value) {
        Uri uri = Uri.parse(value);
        if (!"http".equalsIgnoreCase(uri.getScheme()) && !"https".equalsIgnoreCase(uri.getScheme())) return;
        try { startActivity(new Intent(Intent.ACTION_VIEW, uri)); }
        catch (android.content.ActivityNotFoundException ignored) {}
    }

    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request == WIFI_SETTINGS && setupMode) {
            showManualSetup("If you joined the setup network, tap Open setup.");
        }
        if (request == 1 && files != null) {
            files.onReceiveValue(WebChromeClient.FileChooserParams.parseResult(result, data));
            files = null;
        }
    }

    @Override public void onBackPressed() {
        if (setupMode) {
            leaveSetup();
            loading = false;
            web.removeCallbacks(timeout);
            web.stopLoading();
            if (address.isEmpty()) showHome();
            else connect();
            return;
        }
        if (web.canGoBack()) web.goBack();
        else super.onBackPressed();
    }
}
