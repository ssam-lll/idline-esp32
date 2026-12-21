"""Constant-time token authentication and HMAC command signing for IDLine API."""

import hashlib
import hmac
import os

from django.conf import settings
from rest_framework import authentication, exceptions, permissions


TOKEN_HEADER = "X-IDLine-Token"


class APITokenNotConfigured(exceptions.APIException):
    """Fail closed when IDLINE_API_TOKEN is missing from the server environment."""

    status_code = 503
    default_detail = "IDLINE_API_TOKEN no esta configurado en el servidor."
    default_code = "api_token_not_configured"


def get_configured_api_token() -> str:
    """Resolve the shared API token from environment or Django settings."""
    env_token = os.environ.get("IDLINE_API_TOKEN")
    if env_token is not None:
        return env_token.strip()
    return str(getattr(settings, "IDLINE_API_TOKEN", "")).strip()


def extract_request_token(request) -> str:
    """Extract token from X-IDLine-Token or Authorization: Bearer <token>."""
    token = request.headers.get(TOKEN_HEADER, "").strip()
    if token:
        return token

    auth_header = request.headers.get("Authorization", "").strip()
    if auth_header:
        parts = auth_header.split(None, 1)
        if len(parts) == 2 and parts[0].lower() == "bearer":
            return parts[1].strip()

    return ""


def sign_command(cmd_id: int, cmd: str, token: str | None = None) -> str:
    """Compute lowercase hex HMAC-SHA256 signature over '<id>:<cmd>'."""
    secret = (token if token is not None else get_configured_api_token()).strip()
    if not secret:
        raise APITokenNotConfigured()
    message = f"{cmd_id}:{cmd}".encode("utf-8")
    return hmac.new(secret.encode("utf-8"), message, hashlib.sha256).hexdigest()


class IDLineTokenAuthentication(authentication.BaseAuthentication):
    """Authenticate requests via constant-time comparison against IDLINE_API_TOKEN."""

    keyword = "Bearer"

    def authenticate(self, request):
        expected = get_configured_api_token()
        if not expected:
            raise APITokenNotConfigured()

        provided = extract_request_token(request)
        if not provided:
            raise exceptions.AuthenticationFailed(
                f"Falta token de autenticacion ({TOKEN_HEADER} o Authorization: Bearer)."
            )

        if not hmac.compare_digest(
            provided.encode("utf-8"),
            expected.encode("utf-8"),
        ):
            raise exceptions.AuthenticationFailed("Token de autenticacion invalido.")

        return (None, {"authenticated": True, "auth_scheme": "idline_token"})

    def authenticate_header(self, request):
        return f'{self.keyword} realm="idline"'


class IsIDLineTokenAuthenticated(permissions.BasePermission):
    """Require request.auth to be verified by IDLineTokenAuthentication."""

    def has_permission(self, request, view):
        return isinstance(request.auth, dict) and request.auth.get("authenticated") is True


class IDLineWriteTokenAuthentication(IDLineTokenAuthentication):
    """Authenticate only unsafe/write methods (e.g. POST) via IDLineTokenAuthentication."""

    def authenticate(self, request):
        if request.method in permissions.SAFE_METHODS:
            return None
        return super().authenticate(request)


class IsIDLineTokenAuthenticatedOrReadOnly(permissions.BasePermission):
    """Allow safe read methods publicly; require token auth for write methods."""

    def has_permission(self, request, view):
        if request.method in permissions.SAFE_METHODS:
            return True
        return isinstance(request.auth, dict) and request.auth.get("authenticated") is True
