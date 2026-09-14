"""The HTTP byte boundary: bounded JSON decoding before request DTO validation."""
from fastapi import HTTPException, Request
from fastapi.routing import APIRoute
from openocean_service.models.structured import MAX_JSON_BYTES, parse_json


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
