"""The HTTP byte boundary: bounded JSON decoding before request DTO validation."""
from fastapi import HTTPException, Request
from fastapi.routing import APIRoute
from starlette.formparsers import MultiPartException, MultiPartParser, parse_options_header
from openocean_service.models.structured import MAX_JSON_BYTES, parse_json


class BoundedUploadParser(MultiPartParser):
    """Apply file budgets while the library parser feeds its spool, not afterwards."""
    def __init__(self, headers, stream, *, policy, **kwargs):
        super().__init__(headers, stream, **kwargs)
        self._policy = policy
        self._file_bytes = 0
        self._header_bytes = 0
        self._aggregate_file_bytes = 0

    def on_part_begin(self):
        super().on_part_begin()
        self._file_bytes = 0
        self._header_bytes = 0

    def _charge_header(self, size):
        self._header_bytes += size
        if self._header_bytes > 64 * 1024:
            raise HTTPException(status_code=413, detail="multipart part headers exceed 64 KiB")

    def on_header_field(self, data: bytes, start: int, end: int):
        self._charge_header(end - start)
        super().on_header_field(data, start, end)

    def on_header_value(self, data: bytes, start: int, end: int):
        self._charge_header(end - start)
        super().on_header_value(data, start, end)

    def on_part_data(self, data: bytes, start: int, end: int):
        if self._current_part.file is not None:
            self._file_bytes += end - start
            self._aggregate_file_bytes += end - start
            if (self._file_bytes > self._policy.upload_file_bytes or
                    self._aggregate_file_bytes > self._policy.upload_total_bytes):
                raise HTTPException(status_code=413, detail="upload exceeds PerformancePolicy file/aggregate byte limit")
        super().on_part_data(data, start, end)


class StructuredJsonRequest(Request):
    async def body(self) -> bytes:
        if not hasattr(self, "_body"):
            data = bytearray()
            async for chunk in self.stream():
                if len(data) + len(chunk) > MAX_JSON_BYTES:
                    raise HTTPException(status_code=413, detail="request exceeds JSON byte budget")
                data.extend(chunk)
            self._body = bytes(data)
        return self._body

    async def _get_form(self, *, max_files=1000, max_fields=1000, max_part_size=1024 * 1024):
        content_type, _ = parse_options_header(self.headers.get("Content-Type", ""))
        if (content_type != b"multipart/form-data" or
                not self.url.path.endswith("/plugins/install-upload")):
            return await super()._get_form(max_files=max_files, max_fields=max_fields, max_part_size=max_part_size)
        if self._form is None:
            policy = self.app.state.engine_service.config.performance
            # Multipart headers/field data have their own finite overhead allowance.
            wire_limit = policy.upload_total_bytes + policy.upload_file_count * 64 * 1024 + 1024 * 1024

            async def bounded_stream():
                received = 0
                async for chunk in self.stream():
                    received += len(chunk)
                    if received > wire_limit:
                        raise HTTPException(status_code=413, detail="multipart request exceeds PerformancePolicy upload/framing byte limit")
                    yield chunk

            parser = BoundedUploadParser(self.headers, bounded_stream(), policy=policy,
                max_files=min(max_files, policy.upload_file_count),
                max_fields=min(max_fields, policy.upload_file_count),
                max_part_size=min(max_part_size, 64 * 1024))
            try:
                self._form = await parser.parse()
            except MultiPartException as exc:
                raise HTTPException(status_code=400, detail=exc.message) from exc
        return self._form

    async def json(self):
        if not hasattr(self, "_json"):
            raw = await self.body()
            try:
                self._json = parse_json(raw.decode("utf-8"))
            except (ValueError, UnicodeError) as error:
                raise HTTPException(status_code=400, detail=str(error)) from error
        return self._json


class StructuredJsonRoute(APIRoute):
    def get_route_handler(self):
        handler = super().get_route_handler()
        async def receive(request: Request):
            return await handler(StructuredJsonRequest(request.scope, request.receive))
        return receive
